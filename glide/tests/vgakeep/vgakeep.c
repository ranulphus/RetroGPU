/* vgakeep.c - MGAGLIDE's vga_keep=1 on the Matrox cards (glide/docs/config.md): the first 256 KB of video memory,
 * the VGA's, survive Glide's window, its clears, draws, texture loads, LFB writes and swaps, and the display shows
 * the buffers where they now are. It also measures where Mode X's writes through A0000 (chain 4 off, one plane at a
 * time by the map mask) land in video memory while Glide has the card: the question behind the key.
 *
 *   VGAKEEP [--glide=PATH]
 *
 * For 640x480 (the game's buffers shown as they are) and 320x200 (drawn apart, scaled into a 640x480 display):
 *   open      a pattern written into the first 256 KB through the card's own mapping, with the display mode set
 *             already, is still there after grSstWinOpen (its mode set and its size probe leave it). The BIOS's
 *             own mode set is measured apart (HX-STAT vgakeep bios): in 86Box the G100's BIOS keeps the memory
 *             with 4F02h bit 15, the G200's, G400's and G450's clear the first 256 KB at every mode set even
 *             with it, so there the check is skipped (said in an HX-STAT);
 *   frames    written again, it is still there after frames of clears, triangles, a texture, LFB writes to both
 *             buffers and swaps;
 *   display   the picture on the monitor (86Box's unit tester) is video memory from the CRTC's start address on,
 *             at the CRTC's pitch; with vga_keep=1 the start is past the 256 KB;
 *   page      the VGA window's page (CRTCEXT4), set to 5 before grSstWinOpen as another program might leave it,
 *             is 0 after it and still 0 after the frames' swaps (their 4F07s), so A0000 stays in the 256 KB.
 * With MGAGLIDE vga_keep=1 every byte must survive. Without it (the control) the damage is counted and expected:
 * the test passes when Glide's buffers overwrote part of it, so it would see the fault it guards against. Run with
 * gamma=0 too (a linear ramp, so the monitor's pixels are the memory's). HX-STAT a0000 says where the window's
 * writes landed (informative: no test). */
#include "hx.h"
#include "glbind.h"
#include "mga/hal.h"
#include "mga/sys.h"
#include <conio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define KEEP_BYTES (256u << 10)
#define SCAN_BYTES (512u << 10)

static volatile uint8_t *vram;          /* (the card's frame buffer, this program's own mapping) */
static int keep;                        /* MGAGLIDE has vga_keep=1 */
static uint32_t bios_again;             /* bytes the BIOS's mode set changes when the mode is set already */

static uint32_t pat(uint32_t i, uint32_t seed)
{
    uint32_t v = (i + seed) * 2654435761u;
    return v ^ (v >> 15) ^ seed;
}

static void put_pattern(uint32_t seed)
{
    volatile uint32_t *p = (volatile uint32_t *)vram;
    uint32_t i;
    for (i = 0; i < KEEP_BYTES / 4; i++)
        p[i] = pat(i, seed);
    (void)inp(0x3DA);                   /* (the writes out of any write-combining buffer before Glide draws) */
}

/* Bytes of the first 256 KB no longer as written; the first changed offset in *first. */
static uint32_t damaged(uint32_t seed, uint32_t *first)
{
    volatile uint32_t *p = (volatile uint32_t *)vram;
    uint32_t i, n = 0, v, w;
    *first = 0xFFFFFFFFu;
    for (i = 0; i < KEEP_BYTES / 4; i++) {
        v = p[i];
        w = pat(i, seed);
        if (v != w) {
            int b;
            if (*first == 0xFFFFFFFFu)
                *first = i * 4;
            for (b = 0; b < 4; b++)
                n += ((v ^ w) >> (8 * b) & 0xFF) != 0;
        }
    }
    return n;
}

/* 640x480 at 16 bits (what both sizes below are shown in) by the BIOS with 4F02h bit 15, as grSstWinOpen sets it
 * with vga_keep=1: 0 when set. */
static int bios_set(void)
{
    mga_vbe_mode m;
    int pitch = 0;
    return vbe_find_mode(640, 480, 16, &m) == 0 && vbe_set_mode_keep(&m, 1024, &pitch) == 0 ? 0 : -1;
}

static uint8_t rd(int port, int idx) { outp(port, idx); return (uint8_t)inp(port + 1); }
static void wr(int port, int idx, int v) { outp(port, idx); outp(port + 1, v); }

/* The CRTC's start address and pitch in bytes: startadd (8-byte units: 0Dh, 0Ch, CRTCEXT0 3:0 and 6) and the
 * offset (16-byte units: 13h, CRTCEXT0 5:4), docs/matrox-2d.md section 6, docs/matrox-modes.md. */
static void crtc_start(uint32_t *start, uint32_t *pitch)
{
    uint32_t e0 = rd(0x3DE, 0), a;
    a = rd(0x3D4, 0x0D) | ((uint32_t)rd(0x3D4, 0x0C) << 8) | ((e0 & 0x0F) << 16) | ((e0 & 0x40) << 14);
    *start = a * 8;
    *pitch = (rd(0x3D4, 0x13) | ((e0 & 0x30) << 4)) * 16u;
}

static void wait_frames(int n)
{
    long spin;
    while (n-- > 0) {
        for (spin = 0; spin < 2000000L && (inp(0x3DA) & 8); spin++)
            ;
        for (spin = 0; spin < 2000000L && !(inp(0x3DA) & 8); spin++)
            ;
    }
}

/* Mode X's writes through A0000 while Glide has the card: chain 4 off, write mode 0, the 64 KB map at A0000, each
 * plane by the map mask at one address; where they landed in the first 512 KB (zeroed first), read back through the
 * window too. The VGA's registers go back as they were. */
static void probe_a0000(const char *name)
{
    static const uint32_t at[2] = { 0x2340, 0x8765 };   /* (an address on a dword and one not) */
    volatile uint8_t *win = (volatile uint8_t *)0xA0000;
    uint8_t sr2 = rd(0x3C4, 2), sr4 = rd(0x3C4, 4), gr1 = rd(0x3CE, 1), gr3 = rd(0x3CE, 3), gr4 = rd(0x3CE, 4),
            gr5 = rd(0x3CE, 5), gr6 = rd(0x3CE, 6), gr8 = rd(0x3CE, 8), ext3 = rd(0x3DE, 3), ext4 = rd(0x3DE, 4);
    char line[256];
    int k, p, n = 0, len;
    uint32_t i;
    uint8_t back[2][4];
    memset((void *)vram, 0, SCAN_BYTES);
    (void)inp(0x3DA);
    wr(0x3C4, 4, 0x06);                 /* chain 4 off, odd/even off, more than 64 KB */
    wr(0x3CE, 1, 0x00);
    wr(0x3CE, 3, 0x00);
    wr(0x3CE, 5, 0x40);                 /* write mode 0 (Mode X's 0x40: the 256-colour shift) */
    wr(0x3CE, 6, 0x05);                 /* A0000 64 KB, graphics */
    wr(0x3CE, 8, 0xFF);
    for (k = 0; k < 2; k++)
        for (p = 0; p < 4; p++) {
            wr(0x3C4, 2, 1 << p);
            win[at[k]] = (uint8_t)(0xA0 | (k << 4) | p);
        }
    for (k = 0; k < 2; k++)
        for (p = 0; p < 4; p++) {
            wr(0x3CE, 4, p);
            back[k][p] = win[at[k]];
        }
    wr(0x3C4, 2, sr2); wr(0x3C4, 4, sr4); wr(0x3CE, 1, gr1); wr(0x3CE, 3, gr3); wr(0x3CE, 4, gr4);
    wr(0x3CE, 5, gr5); wr(0x3CE, 6, gr6); wr(0x3CE, 8, gr8);
    len = snprintf(line, sizeof line, "HX-STAT a0000 %s mgamode=%d page=%02x landed:", name, ext3 >> 7, ext4);
    for (i = 0; i < SCAN_BYTES; i++)
        if (vram[i] && n++ < 10 && len < (int)sizeof line - 16)
            len += snprintf(line + len, sizeof line - (size_t)len, " %05lx=%02x", (unsigned long)i, vram[i]);
    if (len < (int)sizeof line - 40)
        snprintf(line + len, sizeof line - (size_t)len, "%s (%d) read %02x%02x%02x%02x %02x%02x%02x%02x",
                 n ? "" : " none", n, back[0][0], back[0][1], back[0][2], back[0][3], back[1][0], back[1][1],
                 back[1][2], back[1][3]);
    hx_log("%s", line);
    hx_log("HX-STAT a0000 %s planar would be %05lx-%05lx and %05lx-%05lx; linear %05lx and %05lx", name,
           (unsigned long)(at[0] << 2), (unsigned long)((at[0] << 2) + 3), (unsigned long)(at[1] << 2),
           (unsigned long)((at[1] << 2) + 3), (unsigned long)(((uint32_t)ext4 << 16) + at[0]),
           (unsigned long)(((uint32_t)ext4 << 16) + at[1]));
}

static void vtx(GrVertex *v, float x, float y, float s, float t, int rgb)
{
    memset(v, 0, sizeof *v);
    v->x = x; v->y = y;
    v->r = (float)((rgb >> 16) & 255); v->g = (float)((rgb >> 8) & 255); v->b = (float)(rgb & 255); v->a = 255;
    v->ooz = 32768.0f; v->oow = 1.0f;
    v->tmuvtx[0].sow = s; v->tmuvtx[0].tow = t; v->tmuvtx[0].oow = 1.0f;
}

static void tri(float x0, float y0, float x1, float y1, float x2, float y2, int rgb)
{
    GrVertex a, b, c;
    vtx(&a, x0, y0, 0, 0, rgb);
    vtx(&b, x1, y1, 255, 0, rgb ^ 0x00FF00);
    vtx(&c, x2, y2, 0, 255, rgb ^ 0xFF0000);
    gl.grDrawTriangle(&a, &b, &c);
}

/* Frames as a game draws them: clears of colour and depth, flat and textured triangles, LFB writes into the back
 * and the front buffer, swaps. */
static void frames(int w, int h, int n)
{
    static uint16_t tex[64 * 64], blk[32 * 32];
    GrTexInfo ti;
    FxU32 addr = gl.grTexMinAddress(GR_TMU0);
    int f, x, y;
    for (y = 0; y < 64; y++)
        for (x = 0; x < 64; x++)
            tex[y * 64 + x] = (uint16_t)((((x ^ y) & 8) ? 0xF800 : 0x07E0) | (x >> 1));
    ti.smallLod = GR_LOD_64; ti.largeLod = GR_LOD_64; ti.aspectRatio = GR_ASPECT_1x1;
    ti.format = GR_TEXFMT_RGB_565; ti.data = tex;
    gl.grTexDownloadMipMap(GR_TMU0, addr, GR_MIPMAPLEVELMASK_BOTH, &ti);
    gl.grDepthBufferMode(GR_DEPTHBUFFER_ZBUFFER);
    gl.grDepthBufferFunction(GR_CMP_LESS);
    gl.grDepthMask(FXTRUE);
    for (f = 0; f < n; f++) {
        gl.grBufferClear(0x00203040u + (FxU32)f * 0x00010203u, 0, 0xFFFF);
        gl.grColorCombine(GR_COMBINE_FUNCTION_LOCAL, GR_COMBINE_FACTOR_NONE, GR_COMBINE_LOCAL_ITERATED,
                          GR_COMBINE_OTHER_NONE, FXFALSE);
        tri(w * 0.05f, h * 0.05f, w * 0.95f, h * 0.15f, w * 0.2f, h * 0.9f, 0xFF4000);
        tri(0, 0, (float)w, 0, 0, 3, 0xFFFFFF);         /* (the top rows: the first bytes of each buffer) */
        gl.grTexSource(GR_TMU0, addr, GR_MIPMAPLEVELMASK_BOTH, &ti);
        gl.grTexCombineFunction(GR_TMU0, GR_TEXTURECOMBINE_DECAL);
        gl.grColorCombine(GR_COMBINE_FUNCTION_SCALE_OTHER, GR_COMBINE_FACTOR_ONE, GR_COMBINE_LOCAL_NONE,
                          GR_COMBINE_OTHER_TEXTURE, FXFALSE);
        tri(w * 0.5f, h * 0.3f, w * 0.98f, h * 0.6f, w * 0.6f, h * 0.98f, 0xFFFFFF);
        for (y = 0; y < 32; y++)
            for (x = 0; x < 32; x++)
                blk[y * 32 + x] = (uint16_t)((x * 2048) ^ (y * 33) ^ (f * 1111));
        gl.grLfbWriteRegion(GR_BUFFER_BACKBUFFER, 0, 0, GR_LFB_SRC_FMT_565, 32, 32, 64, blk);
        gl.grLfbWriteRegion(GR_BUFFER_FRONTBUFFER, (FxU32)(w - 32), 0, GR_LFB_SRC_FMT_565, 32, 32, 64, blk);
        gl.grBufferSwap(1);
    }
    gl.grSstIdle();
}

static uint16_t screen565(const uint8_t *bgrx)
{
    return (uint16_t)(((bgrx[2] >> 3) << 11) | ((bgrx[1] >> 2) << 5) | (bgrx[0] >> 3));
}

/* The monitor's picture against video memory from the CRTC's start: mismatching pixels of rows 0, 1, the middle
 * and the last (-1: no unit tester). */
static int display_check(const char *name, uint32_t start, uint32_t pitch)
{
    static uint8_t bgrx[1600 * 4];
    uint16_t sw = 0, sh = 0;
    int rows[4], r, x, bad = 0;
    if (!hx_ut_present() || hx_ut_capture(&sw, &sh) != 0 || sw > 1600 || !sh)
        return -1;
    rows[0] = 0; rows[1] = 1; rows[2] = sh / 2; rows[3] = sh - 1;
    for (r = 0; r < 4; r++) {
        const volatile uint16_t *m = (const volatile uint16_t *)(vram + start + (uint32_t)rows[r] * pitch);
        if (hx_ut_read(0, rows[r], sw, 1, bgrx) != 0)
            return -2;
        for (x = 0; x < sw; x++)
            if (screen565(bgrx + x * 4) != m[x] && bad++ < 3)
                hx_log("HX-STAT vgakeep %s display (%d,%d) shows %04x, memory at the start %04x", name, x, rows[r],
                       screen565(bgrx + x * 4), m[x]);
    }
    return bad;
}

#define LEFT_PAGE 5                     /* (a window page another program left, outside the 256 KB) */

/* The VGA window's page (CRTCEXT4) checked: 0 with vga_keep=1, reported without. */
static void page_check(const char *name, const char *when)
{
    char t[40];
    unsigned page = rd(0x3DE, 4);
    snprintf(t, sizeof t, "%s-page-%s", name, when);
    if (keep)
        hx_test(t, page == 0, "the VGA window's page (CRTCEXT4) is %u, %s (%u before grSstWinOpen)", page, when,
                LEFT_PAGE);
    else
        hx_log("HX-STAT vgakeep %s control: CRTCEXT4 %u (%u before grSstWinOpen)", t, page, LEFT_PAGE);
}

static void one(GrScreenResolution_t code, int w, int h, const char *name, uint32_t seed)
{
    uint32_t n, first, start = 0, pitch = 0;
    int bad;
    char t[32];
    (void)bios_set();                   /* (the display mode already set: what grSstWinOpen itself adds is seen) */
    put_pattern(seed);
    wr(0x3DE, 4, LEFT_PAGE);
    hx_log("HX-STAT vgakeep %s CRTCEXT4 %u before grSstWinOpen", name, rd(0x3DE, 4));
    if (!gl.grSstWinOpen(0, code, GR_REFRESH_60Hz, GR_COLORFORMAT_ARGB, GR_ORIGIN_UPPER_LEFT, 2, 1)) {
        hx_test(name, 0, "grSstWinOpen failed");
        return;
    }
    page_check(name, "open");
    n = damaged(seed, &first);
    if (n)
        hx_log("HX-STAT vgakeep %s open: at %05lx %08lx, written %08lx; BIOS data 0040:0088 = %02x", name,
               (unsigned long)first, (unsigned long)((volatile uint32_t *)vram)[first / 4],
               (unsigned long)pat(first / 4, seed), *(volatile uint8_t *)sys_real_ptr(0x40, 0x88));
    snprintf(t, sizeof t, "%s-open", name);
    if (keep && bios_again)
        hx_log("HX-STAT vgakeep %s not checked: the BIOS's own mode set changes %lu bytes; grSstWinOpen %lu", t,
               (unsigned long)bios_again, (unsigned long)n);
    else if (keep)
        hx_test(t, n == 0, "%lu bytes of the first 256 KB changed by grSstWinOpen (first at %05lx)",
                (unsigned long)n, (unsigned long)first);
    else
        hx_log("HX-STAT vgakeep %s control: grSstWinOpen changed %lu bytes (first at %05lx)", t, (unsigned long)n,
               (unsigned long)first);
    probe_a0000(name);
    put_pattern(seed ^ 0x5A5A5A5Au);
    frames(w, h, 6);
    page_check(name, "swaps");
    n = damaged(seed ^ 0x5A5A5A5Au, &first);
    snprintf(t, sizeof t, "%s-frames", name);
    if (keep)
        hx_test(t, n == 0, "%lu bytes of the first 256 KB changed by clears, draws, LFB writes and swaps "
                "(first at %05lx)", (unsigned long)n, (unsigned long)first);
    else
        hx_test(t, n != 0, "control (vga_keep=0): Glide's buffers changed %lu bytes of the first 256 KB (first at "
                "%05lx)", (unsigned long)n, (unsigned long)first);
    wait_frames(3);
    crtc_start(&start, &pitch);
    bad = display_check(name, start, pitch);
    snprintf(t, sizeof t, "%s-display", name);
    hx_log("HX-STAT vgakeep %s start=%06lx pitch=%lu screen_bad=%d", name, (unsigned long)start,
           (unsigned long)pitch, bad);
    hx_test(t, bad >= 0 && (!keep || start >= KEEP_BYTES), "the monitor shows memory from %06lx at %lu bytes a line "
            "(%d pixels differ%s)", (unsigned long)start, (unsigned long)pitch, bad,
            keep && start < KEEP_BYTES ? ", start inside the 256 KB" : "");
    {
        /* Does anything in Glide's frames (the swaps' 4F07 among them) write the page? Another value set while the
         * window is open, two frames, read back (informative), then 0 again. */
        unsigned after;
        wr(0x3DE, 4, LEFT_PAGE);
        frames(w, h, 2);
        after = rd(0x3DE, 4);
        wr(0x3DE, 4, 0);
        hx_log("HX-STAT vgakeep %s CRTCEXT4 set to %u with the window open, %u after two frames' swaps (%s)", name,
               LEFT_PAGE, after, after == LEFT_PAGE ? "nothing wrote it" : "written");
    }
    gl.grSstWinClose();
}

int main(int argc, char **argv)
{
    char err[128] = "";
    int missing;
    const char *path, *e;
    hx_init(argc, argv, "vgakeep");
    e = getenv("MGAGLIDE");
    keep = e && strstr(e, "vga_keep=1") != NULL;
    if (mga_find(&mga) != 0 || mga_map(&mga) != 0) {
        hx_test("find", 0, "no Matrox card");
        hx_done(HX_INIT_FAILED);
    }
    vram = mga_fb;
    hx_log("HX-STAT vgakeep card=%04x family=%s vga_keep=%d", mga.device_id, mga_family_name(mga.family), keep);
    path = hx_args.glide ? hx_args.glide : "C:\\TEST\\GLIDE2X.OVL";
    if (!glbind_load(path, &missing, err, sizeof err)) {
        hx_test("load", 0, "%s: %s", path, err);
        hx_done(HX_INIT_FAILED);
    }
    gl.grGlideInit();
    {
        GrHwConfiguration hw;
        if (!gl.grSstQueryHardware(&hw) || hw.num_sst < 1) {
            hx_test("open", 0, "no hardware");
            hx_done(HX_INIT_FAILED);
        }
        gl.grSstSelect(0);
    }
    {
        /* The BIOS's mode set alone, with 4F02h bit 15 (as grSstWinOpen sets it with vga_keep=1), from text mode and
         * again in the mode: does it clear the first 256 KB? (A Matrox BIOS ignores bit 15 while 0040:0088 bit 7 is
         * set.) */
        uint32_t n, first, again_first;
        put_pattern(0x0F1E2D3Cu);
        if (bios_set() != 0) {
            hx_test("bios", 0, "no 640x480 16-bit mode");
            hx_done(HX_INIT_FAILED);
        }
        n = damaged(0x0F1E2D3Cu, &first);
        put_pattern(0x3C2D1E0Fu);
        (void)bios_set();
        bios_again = damaged(0x3C2D1E0Fu, &again_first);
        hx_log("HX-STAT vgakeep bios 4F02h|8000h changed %lu bytes of the first 256 KB from text mode (first at %05lx), "
               "%lu set again (first at %05lx); 0040:0088 = %02x", (unsigned long)n, (unsigned long)first,
               (unsigned long)bios_again, (unsigned long)again_first, *(volatile uint8_t *)sys_real_ptr(0x40, 0x88));
    }
    one(GR_RESOLUTION_640x480, 640, 480, "640x480", 0x13579BDFu);
    one(GR_RESOLUTION_320x200, 320, 200, "320x200", 0x2468ACE0u);
    gl.grGlideShutdown();
    hx_done(0);
    return 0;
}
