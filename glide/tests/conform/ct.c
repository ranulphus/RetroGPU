/* ct.c - conformance-test driver: CONFORM.EXE <test> [--glide=PATH] [--dosleft=KB]. */
#include "ct.h"
#include <i86.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *ct_name = "t";
static int ct_frame;
static uint16_t ct_px[CT_W * CT_H];
static uint8_t ct_rgb[CT_W * CT_H * 3];

/* CT_WCPROBE=1 (docs/write-combining.md): with the runtime's window open, the CPU as the game sees it (ring, paging,
 * the write-combining MTRRs: readable here at ring 0, DOS/4GW without a memory manager) and the rate of the CPU's
 * writes through a write-only lock of the back buffer (600 KB a pass for about a second of BIOS ticks): one run with
 * MGAGLIDE=wc=0 and one without say whether the runtime's range took effect. */
#if defined(__WATCOMC__) && defined(__386__)
extern unsigned short ct_cs(void);
#pragma aux ct_cs = "mov ax, cs" __value [__ax];
extern uint32_t ct_cr0(void);
#pragma aux ct_cr0 = ".386p" "mov eax, cr0" __value [__eax];
extern void ct_rdmsr(uint32_t msr, uint32_t *v);
#pragma aux ct_rdmsr = ".586p" "rdmsr" "mov [ebx], eax" "mov [ebx+4], edx" __parm [__ecx] [__ebx] __modify [__eax __edx];
extern uint32_t ct_cpuid1_edx(void);
#pragma aux ct_cpuid1_edx = ".586" "push ebx" "mov eax, 1" "cpuid" "pop ebx" __value [__edx] __modify [__eax __ecx];

static void wc_probe(void)
{
    volatile uint32_t *tick = (volatile uint32_t *)0x46Cu;
    GrLfbInfo_t info;
    uint32_t v[2], m[2], t0, passes = 0;
    unsigned cs = ct_cs(), i, n = 0;
    char ranges[160];
    ranges[0] = 0;
    if (!(cs & 3) && (ct_cpuid1_edx() & (1ul << 12))) {
        for (i = 0; i < 8; i++) {
            ct_rdmsr(0x201 + 2 * i, m);
            if (!(m[0] & 0x800u))
                continue;
            ct_rdmsr(0x200 + 2 * i, v);
            if ((v[0] & 0xFF) == 1 && n < 4)
                n += (unsigned)sprintf(ranges + strlen(ranges), " wc%u=%08lx/%08lx", i, (unsigned long)(v[0] & ~0xFFFul),
                                       (unsigned long)(m[0] & ~0xFFFul)) ? 1 : 0;
        }
    }
    hx_log("HX-STAT wcprobe ring=%u paging=%u%s", cs & 3, (cs & 3) ? 9u : (unsigned)(ct_cr0() >> 31),
           ranges[0] ? ranges : " wc=none");
    info.size = sizeof info;
    if (!gl.grLfbLock(GR_LFB_WRITE_ONLY, GR_BUFFER_BACKBUFFER, GR_LFBWRITEMODE_565, GR_ORIGIN_UPPER_LEFT, FXFALSE, &info))
        return;
    t0 = *tick;
    while (*tick == t0)
        ;
    t0 = *tick;
    while (*tick - t0 < 18u) {
        uint32_t y, x;
        for (y = 0; y < 480; y++) {
            volatile uint32_t *row = (volatile uint32_t *)((uint8_t *)info.lfbPtr + y * info.strideInBytes);
            for (x = 0; x < 320; x++)
                row[x] = y * 0x00010001u ^ x;
        }
        passes++;
    }
    gl.grLfbUnlock(GR_LFB_WRITE_ONLY, GR_BUFFER_BACKBUFFER);
    hx_log("HX-STAT wcprobe lfb passes=%lu of 600 KB in %lu ticks: %lu KB/s", (unsigned long)passes,
           (unsigned long)(*tick - t0), (unsigned long)(passes * 600u * 182u / 10u / (*tick - t0 ? *tick - t0 : 1u)));
}
#endif

int ct_open(int nbuffers, int naux)
{
    GrHwConfiguration hw;
    gl.grGlideInit();
    if (!gl.grSstQueryHardware(&hw) || hw.num_sst < 1) {
        hx_test("open", 0, "no hardware");
        return -1;
    }
    gl.grSstSelect(0);
    if (!gl.grSstWinOpen(0, GR_RESOLUTION_640x480, GR_REFRESH_60Hz, GR_COLORFORMAT_ARGB,
                         GR_ORIGIN_UPPER_LEFT, nbuffers, naux)) {
        hx_test("open", 0, "grSstWinOpen failed");
        return -1;
    }
#if defined(__WATCOMC__) && defined(__386__)
    if (getenv("CT_WCPROBE"))
        wc_probe();
#endif
    return 0;
}

void ct_close(void)
{
    gl.grGlideShutdown();
}

static void save(void)
{
    char name[40];
    int i;
    for (i = 0; i < CT_W * CT_H; i++) {
        uint16_t p = ct_px[i];
        ct_rgb[i * 3 + 0] = (uint8_t)(((p >> 11) & 31) * 255 / 31);
        ct_rgb[i * 3 + 1] = (uint8_t)(((p >> 5) & 63) * 255 / 63);
        ct_rgb[i * 3 + 2] = (uint8_t)((p & 31) * 255 / 31);
    }
    snprintf(name, sizeof name, "%s_%d", ct_name, ct_frame++);
    hx_save_ppm(name, CT_W, CT_H, ct_rgb);
}

void ct_capture(GrBuffer_t buffer)
{
    gl.grSstIdle();
    if (!gl.grLfbReadRegion(buffer, 0, 0, CT_W, CT_H, CT_W * 2, ct_px))
        hx_test("readregion", 0, "grLfbReadRegion failed");
    save();
}

void ct_capture_depth(void)
{
    int i;
    gl.grSstIdle();
    if (!gl.grLfbReadRegion(GR_BUFFER_AUXBUFFER, 0, 0, CT_W, CT_H, CT_W * 2, ct_px))
        hx_test("readregion-aux", 0, "grLfbReadRegion(aux) failed");
    /* Show depth as grey (top 5 bits), repacked as 565 for save(). */
    for (i = 0; i < CT_W * CT_H; i++) {
        uint16_t d = (uint16_t)(ct_px[i] >> 11);
        ct_px[i] = (uint16_t)((d << 11) | (d << 6) | d);
    }
    save();
}

void ct_vtx(GrVertex *v, float x, float y, float r, float g, float b, float a)
{
    memset(v, 0, sizeof *v);
    v->x = x; v->y = y; v->r = r; v->g = g; v->b = b; v->a = a;
    v->ooz = 65535.0f; v->oow = 1.0f;
    v->tmuvtx[0].oow = 1.0f;
}

void ct_tri(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t rgb)
{
    GrVertex a, b, c;
    float r = (float)((rgb >> 16) & 0xFF), g = (float)((rgb >> 8) & 0xFF), bl = (float)(rgb & 0xFF);
    ct_vtx(&a, x0, y0, r, g, bl, 255);
    ct_vtx(&b, x1, y1, r, g, bl, 255);
    ct_vtx(&c, x2, y2, r, g, bl, 255);
    gl.grDrawTriangle(&a, &b, &c);
}

/* --dosleft=KB: conventional memory held (DPMI 0100h) but KB of it in one block, before the runtime opens: a game
 * that needs nearly all of it (DOS-Ports' Car & Driver, 551 of GLOS's 563 KB), where the WARP's DMA rings go to an
 * XMS block (docs/g400-warp.md, "The rings in extended memory"). A program's own, after DOS/4GW's start: DOSHOG.COM
 * can't leave less than DOS/4GW needs to start, which leaves 32 KB rings room. */
static void dos_left(unsigned kb)
{
    union REGS r;
    unsigned held = 0, n, largest = 0;
    for (n = 0; n < 8; n++) {
        memset(&r, 0, sizeof r);
        r.w.ax = 0x0100;
        r.w.bx = 0xFFFFu;
        int386(0x31, &r, &r);           /* (refused: BX the largest block's paragraphs) */
        if (!n)
            largest = r.w.bx;
        if (r.w.bx <= kb * 64u)
            break;
        r.w.bx = n ? r.w.bx : r.w.bx - kb * 64u;    /* (the first block all but KB, any other as big whole) */
        held += r.w.bx;
        r.w.ax = 0x0100;
        int386(0x31, &r, &r);
        if (r.x.cflag)
            break;
    }
    hx_log("HX-STAT dosleft largest=%u held=%u left=%u", largest / 64u, held / 64u, kb);
}

int main(int argc, char **argv)
{
    char err[128] = "";
    int missing, i;
    unsigned dosleft = 0;
    const char *which = NULL;
    const char *path;
    le_module *m;
    for (i = 1; i < argc; i++)
        if (argv[i][0] != '-') {
            which = argv[i];
            memmove(&argv[i], &argv[i + 1], (size_t)(argc - i) * sizeof argv[0]);
            argc--;
            break;
        }
    for (i = 1; i < argc; i++)
        if (!strncmp(argv[i], "--dosleft=", 10)) {
            dosleft = (unsigned)atoi(argv[i] + 10);
            memmove(&argv[i], &argv[i + 1], (size_t)(argc - i) * sizeof argv[0]);
            argc--;
            break;
        }
    hx_init(argc, argv, "conform");
    if (dosleft)
        dos_left(dosleft);
    if (!which) {
        hx_log("usage: CONFORM <test>");
        hx_done(HX_BAD_ARGS);
    }
    path = hx_args.glide ? hx_args.glide : "C:\\TEST\\GLIDE2X.OVL";
    m = glbind_load(path, &missing, err, sizeof err);
    if (!m) {
        hx_test("load", 0, "%s: %s", path, err);
        hx_done(HX_INIT_FAILED);
    }
    {
        static const ct_test *const suites[] = { ct_tests, ct_tex_tests, ct_alpha_tests, ct_fog_tests, ct_lfb_tests, ct_combine_tests, ct_bench_tests, NULL };
        int si;
        for (si = 0; suites[si]; si++)
            for (i = 0; suites[si][i].name; i++) {
                if (!strcmp(suites[si][i].name, which)) {
                    ct_name = suites[si][i].name;
                    hx_log("HX-STAT test=%s what=\"%s\"", ct_name, suites[si][i].what);
                    suites[si][i].fn();
                    hx_done(0);
                }
            }
    }
    hx_log("unknown test %s", which);
    hx_done(HX_BAD_ARGS);
    return 0;
}
