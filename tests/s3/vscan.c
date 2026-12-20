/* vscan.c - VSCAN: what the ViRGE/DX's screen shows (the emulated monitor, 86Box's unit tester) against what is in
 * its memory, mode by mode, with the registers that drive its scan-out (GLOS's report, 2026-12-20: its desktop at
 * 800x600x16 on Loop A's ViRGE/DX came out black in 86Box's captures but for the hardware cursor. The memory itself
 * was black: GLOS packed its colours in a format of no bits, glosfmt-<mode> below; 86Box showed what was there).
 *
 *   VSCAN [hold=SECS] [only=TEXT]
 *
 * For each BIOS mode of 640x480, 800x600 and 1024x768 at 8, 15 and 16 bits that the BIOS offers: the mode set by the
 * BIOS and the linear window opened (the layer's virge_set_mode, as GLOS's own_bios_mode_done opens it), a picture
 * drawn by the CPU (eight colour bars over the top half, eight bands below; none black), then the monitor read:
 * its size, each bar's and band's middle, and the share of black pixels (scan-<mode>); the picture saved
 * (VSnn.PPM, VSCAN-IMG naming its case), the registers (VSCAN-REG), the BIOS's mode information (VSCAN-INFO: the
 * pitch and the colour fields, VBE 1.2's at 1Fh-24h and VBE 3's linear ones at 32h-3Bh). Then GLOS's own timing over
 * the BIOS's mode at 640x480x16 and 800x600x16 (virge_crtc_compute, virge_mode_set: own-<mode>), and the attach over
 * a BIOS mode of 640x480x16, 800x600x16 and 800x600x8 (rg_s3_attach, a fill by the device, the hardware cursor
 * loaded and shown: attach-<mode>, then detach-<mode>).
 *
 * glosfmt-<mode> (15 and 16 bits): the picture's pixels packed as GLOS's desktop packs them (gfx_px) in the format
 * its display.c takes from this BIOS's mode information after own.c's own_lfb_fix (the banked pitch copied into VBE
 * 3's LinBytesPerScanLine, 32h, where it is 0; then, that field set, the colour fields from VBE 3's 36h-3Bh), the
 * attach's cursor shown: the case passes when the monitor shows what the card's memory holds (its black share
 * within a point of the memory's zero pixels' share, the cursor's colour where it is), whatever that is; VSCAN-GLOS
 * says the format and the memory's zero share. hold= keeps each picture on the screen that long (for someone
 * watching a real card, or run.py --shots; VSCAN-HOLD gives each hold's start in ms from the program's), only= runs
 * the cases whose names hold TEXT.
 *
 * VSCAN-REG lines: the VGA and S3 registers the scan-out reads (MISC, SR01, SR15, SR18, GR05, GR06, AR10, the CRTC's
 * CR01, CR07, CR09, CR0C, CR0D, CR12, CR13, CR14, CR17, S3's CR31, CR32, CR33, CR3A, CR3B, CR42, CR43, CR45, CR51,
 * CR53, CR58, CR5D, CR5E, CR66, CR67, CR69, CR90, CR91) and the streams processor's (MM8180, MM81A0, MM81C0, MM81C4,
 * MM81C8, MM81CC, MM81F0, MM81F4; read with new MMIO turned on for the read, CR53 put back). */
#include "hx.h"
#include "s3/virge.h"
#include "s3/regs_virge.h"
#include "s3/mode.h"
#include "rg/device.h"
#include "rg/s3_dev.h"
#include "mga/sys.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int hold_s, img_n;
static const char *only;
static uint32_t t_start;
static uint8_t *vbuf;                   /* a DOS buffer for 4F01h */
static uint16_t vseg;
static volatile uint8_t *mmio;          /* the test's own map of new MMIO (BAR 0 + 16 MB), for the streams' registers */
static volatile uint8_t *fb;            /* the test's own map of the card's memory */

/* The picture's colours: none black, so a black screen tells. */
static const uint8_t rgb[8][3] = { { 255, 255, 255 }, { 255, 255, 0 }, { 0, 255, 255 }, { 0, 255, 0 },
                                   { 255, 0, 255 }, { 255, 0, 0 }, { 0, 0, 255 }, { 128, 128, 128 } };
#define PAL_BASE 16                     /* 8 bits: the colours at palette indices 16-23 */

static uint8_t cr_r(uint8_t i) { return virge_cr_read(i); }
static void cr_w(uint8_t i, uint8_t v) { virge_cr_write(i, v); }

static uint8_t sr_r(uint8_t i)
{
    sys_outb(0x3C4, i);
    return sys_inb(0x3C5);
}

static uint8_t gr_r(uint8_t i)
{
    sys_outb(0x3CE, i);
    return sys_inb(0x3CF);
}

static uint8_t ar_r(uint8_t i)
{
    uint8_t v;
    (void)sys_inb(0x3DA);                       /* (the flip-flop to the index) */
    sys_outb(0x3C0, (uint8_t)(i | 0x20));       /* (the palette's access bit kept: the screen stays on) */
    v = sys_inb(0x3C1);
    (void)sys_inb(0x3DA);
    sys_outb(0x3C0, 0x20);
    return v;
}

static void unlock(void)
{
    cr_w(0x38, 0x48);
    cr_w(0x39, 0xA5);
    sys_outb(0x3C4, 0x08), sys_outb(0x3C5, 0x06);
}

static uint32_t mm_r(uint32_t off) { return *(volatile uint32_t *)(mmio + off); }

static void regs(const char *tag)
{
    uint8_t cr53;
    uint32_t ps_ctrl, blend, fb0, fb1, stride, dbuf, start, size;
    unlock();
    hx_log("VSCAN-REG %s misc=%02x sr01=%02x sr15=%02x sr18=%02x sr12=%02x sr13=%02x gr05=%02x gr06=%02x ar10=%02x "
           "cr01=%02x cr07=%02x cr09=%02x cr0c=%02x cr0d=%02x cr12=%02x cr13=%02x cr14=%02x cr17=%02x", tag,
           sys_inb(0x3CC), sr_r(0x01), sr_r(0x15), sr_r(0x18), sr_r(0x12), sr_r(0x13), gr_r(0x05), gr_r(0x06),
           ar_r(0x10), cr_r(0x01), cr_r(0x07), cr_r(0x09), cr_r(0x0C), cr_r(0x0D), cr_r(0x12), cr_r(0x13), cr_r(0x14),
           cr_r(0x17));
    hx_log("VSCAN-REG %s cr31=%02x cr32=%02x cr33=%02x cr3a=%02x cr3b=%02x cr42=%02x cr43=%02x cr45=%02x cr51=%02x "
           "cr53=%02x cr58=%02x cr5d=%02x cr5e=%02x cr66=%02x cr67=%02x cr69=%02x cr90=%02x cr91=%02x", tag,
           cr_r(0x31), cr_r(0x32), cr_r(0x33), cr_r(0x3A), cr_r(0x3B), cr_r(0x42), cr_r(0x43), cr_r(0x45),
           cr_r(0x51), cr_r(0x53), cr_r(0x58), cr_r(0x5D), cr_r(0x5E), cr_r(0x66), cr_r(0x67), cr_r(0x69),
           cr_r(0x90), cr_r(0x91));
    if (!mmio)
        return;
    cr53 = cr_r(0x53);
    cr_w(0x53, (uint8_t)(cr53 | 0x08));
    ps_ctrl = mm_r(VIRGE_PS_CTRL), blend = mm_r(VIRGE_BLEND_CTRL), fb0 = mm_r(VIRGE_PS_FBADDR0);
    fb1 = mm_r(VIRGE_PS_FBADDR1), stride = mm_r(VIRGE_PS_STRIDE), dbuf = mm_r(VIRGE_DBUF_CTRL);
    start = mm_r(VIRGE_PS_START), size = mm_r(VIRGE_PS_SIZE);
    cr_w(0x53, cr53);
    hx_log("VSCAN-REG %s ps_ctrl=%08lx blend=%08lx ps_fb0=%08lx ps_fb1=%08lx ps_stride=%08lx dbuf=%08lx ps_start=%08lx "
           "ps_size=%08lx", tag, (unsigned long)ps_ctrl, (unsigned long)blend, (unsigned long)fb0,
           (unsigned long)fb1, (unsigned long)stride, (unsigned long)dbuf, (unsigned long)start, (unsigned long)size);
}

static void frames(int n)
{
    int k;
    for (k = 0; k < n; k++) {
        uint32_t t0 = sys_time_us();
        while ((sys_inb(0x3DA) & 0x08) && sys_time_us() - t0 < 100000)
            ;
        while (!(sys_inb(0x3DA) & 0x08) && sys_time_us() - t0 < 100000)
            ;
    }
}

static void hold(const char *tag)
{
    uint32_t t0 = sys_time_us();
    if (hold_s)
        hx_log("VSCAN-HOLD %s at=%lu ms for %d s", tag, (unsigned long)((t0 - t_start) / 1000u), hold_s);
    while (hold_s && sys_time_us() - t0 < (uint32_t)hold_s * 1000000u)
        ;
}

static void palette(void)
{
    int i;
    sys_outb(0x3C8, PAL_BASE);
    for (i = 0; i < 8; i++) {
        sys_outb(0x3C9, (uint8_t)(rgb[i][0] >> 2));
        sys_outb(0x3C9, (uint8_t)(rgb[i][1] >> 2));
        sys_outb(0x3C9, (uint8_t)(rgb[i][2] >> 2));
    }
}

static uint32_t pixel(int bits, int c)
{
    const uint8_t *k = rgb[c];
    if (bits == 8)
        return (uint32_t)(PAL_BASE + c);
    if (bits == 15)
        return (uint32_t)(((k[0] >> 3) << 10) | ((k[1] >> 3) << 5) | (k[2] >> 3));
    return (uint32_t)(((k[0] >> 3) << 11) | ((k[1] >> 2) << 5) | (k[2] >> 3));
}

/* The colour at (x, y) of the picture: bars over the top half, bands below (in the other order). */
static int colour_at(int x, int y, int w, int h)
{
    if (y < h / 2)
        return x * 8 / w;
    return 7 - (y - h / 2) * 8 / (h - h / 2);
}

static void draw(uint32_t off, int w, int h, int pitch, int bits)
{
    int x, y, bb = bits == 8 ? 1 : 2;
    uint32_t px[8];
    for (x = 0; x < 8; x++)
        px[x] = pixel(bits, x);
    if (bits == 8)
        palette();
    for (y = 0; y < h; y++) {
        volatile uint8_t *row = fb + off + (uint32_t)y * pitch;
        for (x = 0; x < w; x++) {
            uint32_t v = px[colour_at(x, y, w, h)];
            if (bb == 1)
                row[x] = (uint8_t)v;
            else
                ((volatile uint16_t *)row)[x] = (uint16_t)v;
        }
    }
}

/* The monitor's picture (RGB, cw x ch), saved as VSnn.PPM; NULL with why. */
static uint8_t *grab(const char *tag, uint16_t *cw, uint16_t *ch, char *why, size_t whyn)
{
    uint8_t *px, *rgbp;
    long n, i;
    char name[16];
    frames(3);
    if (!hx_ut_present() || hx_ut_capture(cw, ch) < 0 || !*cw || !*ch) {
        snprintf(why, whyn, "no capture");
        return 0;
    }
    n = (long)*cw * *ch;
    px = (uint8_t *)malloc(n * 4);
    rgbp = (uint8_t *)malloc(n * 3);
    if (!px || !rgbp || hx_ut_read(0, 0, *cw, *ch, px) < 0) {
        free(px), free(rgbp);
        snprintf(why, whyn, "capture not read");
        return 0;
    }
    for (i = 0; i < n; i++)
        rgbp[i * 3 + 0] = px[i * 4 + 2], rgbp[i * 3 + 1] = px[i * 4 + 1], rgbp[i * 3 + 2] = px[i * 4 + 0];
    free(px);
    snprintf(name, sizeof name, "VS%02d", ++img_n);
    hx_log("VSCAN-IMG %s %s", name, tag);
    hx_save_ppm(name, *cw, *ch, rgbp);
    return rgbp;
}

/* The monitor read against the picture: its size, the middles, the black share. With want 0xFFFFFFFF the picture's
   colours are wanted; else that colour (0xRRGGBB) at the point (wx, wy) as well. */
static int look(const char *tag, int w, int h, int wx, int wy, uint32_t want, char *why, size_t whyn)
{
    uint16_t cw = 0, ch = 0;
    uint8_t *rgbp = grab(tag, &cw, &ch, why, whyn);
    long n, i, black = 0;
    int bad = 0, k;
    if (!rgbp)
        return 1;
    n = (long)cw * ch;
    for (i = 0; i < n; i++)
        black += !(rgbp[i * 3] | rgbp[i * 3 + 1] | rgbp[i * 3 + 2]);
    snprintf(why, whyn, "screen %ux%u, %ld%% black", cw, ch, black * 100 / n);
    if (cw != w || ch != h)
        bad = 1;
    for (k = 0; k < 16 && !bad; k++) {
        int x = k < 8 ? k * w / 8 + w / 16 : w / 2;
        int y = k < 8 ? h / 4 : h / 2 + (k - 8) * (h - h / 2) / 8 + (h - h / 2) / 16;
        const uint8_t *c = rgb[colour_at(x, y, w, h)], *g = rgbp + ((long)y * cw + x) * 3;
        if ((g[0] >> 3) != (c[0] >> 3) || (g[1] >> 3) != (c[1] >> 3) || (g[2] >> 3) != (c[2] >> 3)) {
            size_t l = strlen(why);
            snprintf(why + l, whyn - l, "; at %d,%d %02x%02x%02x, wanted %02x%02x%02x", x, y, g[0], g[1], g[2], c[0],
                     c[1], c[2]);
            bad = 1;
        }
    }
    if (want != 0xFFFFFFFFu && !bad && wx < cw && wy < ch) {
        const uint8_t *g = rgbp + ((long)wy * cw + wx) * 3;
        uint32_t got = (uint32_t)g[0] << 16 | (uint32_t)g[1] << 8 | g[2];
        if ((got & 0xF8F8F8u) != (want & 0xF8F8F8u)) {
            size_t l = strlen(why);
            snprintf(why + l, whyn - l, "; at %d,%d %06lx, wanted %06lx", wx, wy, (unsigned long)got,
                     (unsigned long)want);
            bad = 1;
        }
    }
    free(rgbp);
    return bad;
}

/* The BIOS's mode information (4F01h) into vbuf + 512: 0, or -1. */
static const uint8_t *mode_info(uint16_t mode)
{
    sys_rmregs r;
    uint8_t *b = vbuf + 512;
    if (!vbuf)
        return 0;
    memset(b, 0, 256);
    memset(&r, 0, sizeof r);
    r.eax = 0x4F01, r.ecx = mode, r.es = vseg, r.edi = 512;
    if (sys_rm_int(0x10, &r) < 0 || (r.eax & 0xFFFF) != 0x004F)
        return 0;
    return b;
}

static unsigned le16(const uint8_t *p) { return (unsigned)(p[0] | p[1] << 8); }

static void info_line(const char *tag, uint16_t mode)
{
    const uint8_t *b = mode_info(mode);
    if (!b) {
        hx_log("VSCAN-INFO %s mode %03x: no 4F01h", tag, mode);
        return;
    }
    hx_log("VSCAN-INFO %s mode=%03x attr=%04x pitch=%u bpp=%u model=%u vbe12_rgb=%u:%u,%u:%u,%u:%u lfb=%08lx "
           "vbe3_pitch=%u vbe3_rgb=%u:%u,%u:%u,%u:%u", tag, mode, le16(b), le16(b + 0x10), b[0x19], b[0x1B], b[0x1F],
           b[0x20], b[0x21], b[0x22], b[0x23], b[0x24],
           (unsigned long)(b[0x28] | (uint32_t)b[0x29] << 8 | (uint32_t)b[0x2A] << 16 | (uint32_t)b[0x2B] << 24),
           le16(b + 0x32), b[0x36], b[0x37], b[0x38], b[0x39], b[0x3A], b[0x3B]);
}

static int bios_mode(int w, int h, int bits, virge_mode *m, const char *tag)
{
    if (virge_find_mode(w, h, bits, m) != 0) {
        hx_log("VSCAN-SKIP %s: no BIOS mode", tag);
        return -1;
    }
    if (virge_set_mode(m) != 0) {
        hx_test(tag, 0, "mode %03x not set", m->mode);
        return -1;
    }
    info_line(tag, m->mode);
    return 0;
}

static int wanted(const char *tag) { return !only || strstr(tag, only) != 0; }

static void scan_case(int w, int h, int bits)
{
    char tag[32], why[256];
    virge_mode m;
    int r;
    snprintf(tag, sizeof tag, "scan-%dx%dx%d", w, h, bits);
    if (!wanted(tag) || bios_mode(w, h, bits, &m, tag) != 0)
        return;
    draw(0, w, h, m.pitch_bytes, bits);
    regs(tag);
    r = look(tag, w, h, 0, 0, 0xFFFFFFFFu, why, sizeof why);
    hx_test(tag, r == 0, "mode %03x pitch %u: %s", m.mode, m.pitch_bytes, why);
    hold(tag);
}

/* GLOS's own timing over the BIOS's mode of the depth (its display.c with an own mode: virge_set's 8 and 16 bits). */
static void own_case(int w, int h, int bits, const struct hal_timing *t)
{
    char tag[32], why[256];
    virge_mode m;
    struct virge_crtc_set s;
    struct virge_pll p;
    int r;
    snprintf(tag, sizeof tag, "own-%dx%dx%d", w, h, bits);
    if (!wanted(tag) || bios_mode(w, h, bits, &m, tag) != 0)
        return;
    if (virge_crtc_compute(t, bits, (unsigned)w, 1, &s) != 0
        || virge_pll_compute(s.dclk_khz, 14318, 270000, virge.device_id == 0x8A01 ? 7 : 3, &p) != 0) {
        hx_test(tag, 0, "no timing");
        return;
    }
    virge_mode_set(&s, &p);
    draw(0, w, h, w * (bits / 8), bits);
    regs(tag);
    r = look(tag, w, h, 0, 0, 0xFFFFFFFFu, why, sizeof why);
    hx_test(tag, r == 0, "dclk %lu kHz, pitch %d: %s", (unsigned long)p.khz, w * (bits / 8), why);
    hold(tag);
}

/* The attach over a BIOS mode, as GLOS's desktop has one: new MMIO off again (the attach turns it on), the screen
   attached by its address; a fill by the device, the cursor loaded, coloured, shown and moved; the monitor read; then
   the detach and the monitor again. */
static void attach_case(int w, int h, int bits)
{
    char tag[40], why[256];
    virge_mode m;
    rg_attach a;
    const rg_device *d;
    uint8_t andm[512], xorm[512];
    uint32_t fill_rgb = 0x00FF00u;
    int r, fx = w / 2 - 40, fy = h / 4 - 20;
    snprintf(tag, sizeof tag, "attach-%dx%dx%d", w, h, bits);
    if (!wanted(tag) || bios_mode(w, h, bits, &m, tag) != 0)
        return;
    draw(0, w, h, m.pitch_bytes, bits);
    unlock();
    cr_w(0x53, (uint8_t)(cr_r(0x53) & ~0x08));
    memset(&a, 0, sizeof a);
    a.size = sizeof a;
    a.phys = virge.bar0;
    a.fb = (void *)fb;
    a.pitch_bytes = m.pitch_bytes;
    a.width = (uint32_t)w;
    a.height = (uint32_t)h;
    a.bpp = (uint32_t)bits;
    if (!(d = rg_s3_attach(&a))) {
        hx_test(tag, 0, "refused: %s", rg_s3_attach_why());
        return;
    }
    {
        rg_surface sf;
        memset(&sf, 0, sizeof sf);
        sf.off = 0, sf.pitch_bytes = m.pitch_bytes, sf.bpp = bits, sf.width = w, sf.height = h;
        d->target(&sf);
        d->clip(0, 0, w, h);
        d->fill(fx, fy, 80, 40, bits == 16 ? 0x07E0u : bits == 15 ? 0x03E0u : (uint32_t)(PAL_BASE + 3));
        d->sync();
    }
    /* (a 64x64 cursor: its top left 16x16 solid colour 1, the rest the screen) */
    memset(andm, 0xFF, sizeof andm), memset(xorm, 0, sizeof xorm);
    for (r = 0; r < 16; r++)
        andm[r * 8] = andm[r * 8 + 1] = 0x00, xorm[r * 8] = xorm[r * 8 + 1] = 0xFF;
    if (d->cursor_load && d->cursor_load(0, andm, xorm) == 0) {
        d->cursor_colours(0x000000u, 0xFF00FFu);
        d->cursor_move(8, 8);
        d->cursor_show(1);
    }
    regs(tag);
    /* (the fill's middle wanted green; the bars' points outside it) */
    r = look(tag, w, h, fx + 40, fy + 20, fill_rgb, why, sizeof why);
    hx_test(tag, r == 0, "pitch %u, the device's fill and cursor: %s", m.pitch_bytes, why);
    hold(tag);
    rg_s3_detach();
    snprintf(tag, sizeof tag, "detach-%dx%dx%d", w, h, bits);
    regs(tag);
    r = look(tag, w, h, fx + 40, fy + 20, fill_rgb, why, sizeof why);
    hx_test(tag, r == 0, "after the detach: %s", why);
}

/* GLOS's 16-bit desktop format as its display.c takes it (kernel/gfx/display.c's on path): VBE 1.2's colour fields
   (1Fh-24h), or VBE 3's linear ones (36h-3Bh) where the mode's LinBytesPerScanLine (32h) holds the row, which
   own.c's own_lfb_fix has put there for a ViRGE whose BIOS has no linear framebuffer (the banked row, 10h, copied
   where 32h is 0). Its pixels: gfx_px's pack, (v >> (8 - size)) << pos for each colour. */
struct gfmt { unsigned rsize, rpos, gsize, gpos, bsize, bpos; int lin; };

static void glos_format(const uint8_t *mi, int w, int bits, struct gfmt *f)
{
    uint8_t m[256];
    memcpy(m, mi, sizeof m);
    if ((m[0] & 0x80) == 0 && (m[0] & 0x10)) {     /* own_lfb_fix: no LFB in the BIOS's, a graphics mode */
        m[0] |= 0x80;
        if (!(m[0x32] | m[0x33]))
            m[0x32] = m[0x10], m[0x33] = m[0x11];
    }
    f->rsize = m[0x1F], f->rpos = m[0x20], f->gsize = m[0x21], f->gpos = m[0x22], f->bsize = m[0x23], f->bpos = m[0x24];
    f->lin = le16(m + 0x32) >= (unsigned)w * (unsigned)((bits + 7) / 8);
    if (f->lin)
        f->rsize = m[0x36], f->rpos = m[0x37], f->gsize = m[0x38], f->gpos = m[0x39], f->bsize = m[0x3A],
        f->bpos = m[0x3B];
}

static uint32_t glos_pack(unsigned v, unsigned pos, unsigned size) { return (uint32_t)(v >> (8 - size)) << pos; }

static void glosfmt_case(int w, int h, int bits)
{
    char tag[40], why[256];
    virge_mode m;
    rg_attach a;
    const rg_device *d;
    struct gfmt f;
    const uint8_t *mi;
    uint8_t andm[512], xorm[512], *pic;
    uint16_t cw = 0, ch = 0;
    uint32_t px[8];
    long zero = 0, black = 0, n = (long)w * h, x, y;
    int r, bad = 0, cursor = 0;
    snprintf(tag, sizeof tag, "glosfmt-%dx%dx%d", w, h, bits);
    if (!wanted(tag) || bios_mode(w, h, bits, &m, tag) != 0)
        return;
    if (!(mi = mode_info(m.mode))) {
        hx_test(tag, 0, "no 4F01h");
        return;
    }
    glos_format(mi, w, bits, &f);
    for (r = 0; r < 8; r++)
        px[r] = glos_pack(rgb[r][0], f.rpos, f.rsize) | glos_pack(rgb[r][1], f.gpos, f.gsize)
                | glos_pack(rgb[r][2], f.bpos, f.bsize);
    hx_log("VSCAN-GLOS %s format from %s: r=%u:%u g=%u:%u b=%u:%u; the bars' pixels %04lx %04lx %04lx %04lx %04lx "
           "%04lx %04lx %04lx", tag, f.lin ? "VBE 3's 36h-3Bh (32h set by own_lfb_fix)" : "VBE 1.2's 1Fh-24h", f.rsize,
           f.rpos, f.gsize, f.gpos, f.bsize, f.bpos, (unsigned long)px[0], (unsigned long)px[1], (unsigned long)px[2],
           (unsigned long)px[3], (unsigned long)px[4], (unsigned long)px[5], (unsigned long)px[6],
           (unsigned long)px[7]);
    for (y = 0; y < h; y++) {
        volatile uint16_t *row = (volatile uint16_t *)(fb + (uint32_t)y * m.pitch_bytes);
        for (x = 0; x < w; x++) {
            row[x] = (uint16_t)px[colour_at((int)x, (int)y, w, h)];
            zero += row[x] == 0;
        }
    }
    unlock();
    cr_w(0x53, (uint8_t)(cr_r(0x53) & ~0x08));
    memset(&a, 0, sizeof a);
    a.size = sizeof a, a.phys = virge.bar0, a.fb = (void *)fb, a.pitch_bytes = m.pitch_bytes;
    a.width = (uint32_t)w, a.height = (uint32_t)h, a.bpp = (uint32_t)bits;
    if (!(d = rg_s3_attach(&a))) {
        hx_test(tag, 0, "refused: %s", rg_s3_attach_why());
        return;
    }
    memset(andm, 0xFF, sizeof andm), memset(xorm, 0, sizeof xorm);
    for (r = 0; r < 16; r++)
        andm[r * 8] = andm[r * 8 + 1] = 0x00, xorm[r * 8] = xorm[r * 8 + 1] = 0xFF;
    if (d->cursor_load && d->cursor_load(0, andm, xorm) == 0) {
        d->cursor_colours(0x000000u, 0xFF00FFu);
        d->cursor_move(8, 8);
        d->cursor_show(1);
        cursor = 1;
    }
    regs(tag);
    if (!(pic = grab(tag, &cw, &ch, why, sizeof why))) {
        hx_test(tag, 0, "%s", why);
        rg_s3_detach();
        return;
    }
    for (y = 0; y < ch && y < h; y++)
        for (x = 0; x < cw && x < w; x++) {
            const uint8_t *g = pic + (y * cw + x) * 3;
            if (x >= 8 && x < 24 && y >= 8 && y < 24)
                continue;                       /* (the cursor's square) */
            black += !(g[0] | g[1] | g[2]);
        }
    if (cw != w || ch != h)
        bad = 1;
    /* (the screen's black share within a point of the memory's zero share, the cursor's square under it aside) */
    if (black * 100 / (n - 256) > zero * 100 / n + 1 || black * 100 / (n - 256) + 1 < zero * 100 / n)
        bad = 1;
    if (cursor && !bad) {
        const uint8_t *g = pic + (16L * cw + 16) * 3;
        if ((g[0] & 0xF8) != 0xF8 || (g[1] & 0xF8) != 0 || (g[2] & 0xF8) != 0xF8)
            bad = 1;
    }
    hx_test(tag, !bad, "the monitor as the memory: memory %ld%% zero pixels, screen %ux%u %ld%% black, cursor %s",
            zero * 100 / n, cw, ch, black * 100 / (n - 256), cursor ? "shown (ff00ff at 16,16)" : "none");
    free(pic);
    hold(tag);
    rg_s3_detach();
}

int main(int argc, char **argv)
{
    static const int sizes[][2] = { { 640, 480 }, { 800, 600 }, { 1024, 768 } };
    static const int depths[] = { 8, 15, 16 };
    /* (VESA DMT 640x480 and 800x600 at 60 Hz) */
    static const struct hal_timing t640 = { 25175, 640, 16, 96, 48, 480, 10, 2, 33, 0 };
    static const struct hal_timing t800 = { 40000, 800, 40, 128, 88, 600, 1, 4, 23, HAL_T_HPOS | HAL_T_VPOS };
    unsigned i, j;
    hx_init(1, argv, "vscan");                  /* (its own arguments only) */
    for (i = 1; i < (unsigned)argc; i++)
        if (!strncmp(argv[i], "hold=", 5))
            hold_s = atoi(argv[i] + 5);
        else if (!strncmp(argv[i], "only=", 5))
            only = argv[i] + 5;
    t_start = sys_time_us();
    vbuf = (uint8_t *)sys_dos_alloc(1024, &vseg);
    if (virge_find() < 0 || !(fb = (volatile uint8_t *)sys_map_phys(virge.bar0, virge.vram_bytes))) {
        hx_test("map", 0, "no ViRGE mapped");
        hx_done(1);
    }
    mmio = (volatile uint8_t *)sys_map_phys(virge.bar0 + VIRGE_MMIO_OFFSET, VIRGE_MMIO_SIZE);
    hx_test("map", 1, "ViRGE %04x rev %02x at %08lx, %lu KB, MMIO %s", virge.device_id, virge.revision,
            (unsigned long)virge.bar0, (unsigned long)(virge.vram_bytes >> 10), mmio ? "mapped" : "not mapped");
    for (i = 0; i < sizeof sizes / sizeof sizes[0]; i++)
        for (j = 0; j < sizeof depths / sizeof depths[0]; j++)
            scan_case(sizes[i][0], sizes[i][1], depths[j]);
    own_case(640, 480, 16, &t640);
    own_case(800, 600, 16, &t800);
    own_case(800, 600, 8, &t800);
    attach_case(640, 480, 16);
    attach_case(800, 600, 16);
    attach_case(800, 600, 8);
    glosfmt_case(800, 600, 16);
    glosfmt_case(800, 600, 15);
    glosfmt_case(640, 480, 16);
    virge_text_mode();
    if (mmio)
        sys_unmap_phys(mmio, VIRGE_MMIO_SIZE);
    sys_unmap_phys(fb, virge.vram_bytes);
    hx_done(hx_failures() ? 1 : 0);
}
