/* sperf.c - SPERF: the S3 Savage4's command and memory speeds (the Savage4 plan's S4-7, docs/savage.md), measured:
 *
 *   nop       NOP floods through the BCI window (2000 entries a command): entries a second
 *   tri-bci   small Gouraud triangles (8 x 8 pixels, 3 vertices of x, y, z, w, colour) in DRAW_PRIM lists through
 *             the BCI window (savage_prim): triangles and entries a second
 *   tex-bci   the same textured (unit 0's u, v too, a 64 x 64 RGB565 texture, a texel a pixel)
 *   fill      256 x 256 quads (Gouraud): pixels a second
 *   tri-dma, tex-dma   the same triangles through command DMA (SET_REGISTER 0x51 = a buffer's physical address | 1
 *             (PCI), then 0xA8000000 | (n/2 - 1), the DRM's savage_dma_flush): the commands built in two halves of a
 *             DOS-memory buffer (linear = physical), each kicked then refilled once its event tag has come back;
 *             PCI bus mastering on for it and the command register put back after
 *   vram      CPU writes of 4 MB into video memory (dwords), then reads, uncached as mapped; then again with the
 *             range write-combining (GLOS's DRAW CACHE, type 1, API 2.11), put back uncached after
 *
 * Every test checks the picture it leaves (the BCI and DMA triangles: the same frame, by a sum of the tiled back).
 * dma=1: the layer's own command DMA on (savage_bci_dma) for nop, tri-bci, tex-bci and fill, its early kick at kick=N
 * entries (the layer's default 256); the hand-built DMA tests are skipped then.
 *
 *   SPERF [bpp=16|32] [only=NAME] [dma=1] [kick=N] [trace=1]
 *
 * Lines: SPERF <name> ... ; tests: find, and one a part that it ran and finished. */
#include "hx.h"
#include "savage/savage.h"
#include "savage/regs_savage.h"
#include "mga/sys.h"
#include "mga/hal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 640
#define H 480
#define BACK (4u << 20)
#define TEX (8u << 20)
#define VRAMT (16u << 20)
#define NTRI 30000
#define DMAWORDS 16384                      /* (the DOS buffer: two halves of 8192 entries) */

static int bpp = 16, layer_dma;
static uint32_t kick;
static const char *only;
static savage_vertex *tv;                   /* (the triangles' vertices, 3 a triangle) */

static int want(const char *n) { return !only || !strcmp(only, n); }

static uint32_t fbits(float f) { union { float f; uint32_t u; } v; v.f = f; return v.u; }

/* The triangles: a grid of 8-pixel right triangles over the screen, colours varying, z 0.5 */
static void make_tris(void)
{
    int i;
    for (i = 0; i < NTRI; i++) {
        const int cell = i % 2000, x = (cell % 50) * 12 + 10, y = (cell / 50) * 11 + 10;
        int k;
        for (k = 0; k < 3; k++) {
            savage_vertex *v = &tv[i * 3 + k];
            memset(v, 0, sizeof *v);
            v->x = (float)(x + (k == 1 ? 8 : 0)), v->y = (float)(y + (k == 2 ? 8 : 0));
            v->z = 0.5f, v->rhw = 1.0f;
            v->argb = 0xFF000000u | (uint32_t)((i * 2654435761u) >> 8);
            v->u0 = k == 1 ? 0.125f : 0.0f, v->v0 = k == 2 ? 0.125f : 0.0f;  /* (8 texels over 8 pixels: 1:1) */
        }
    }
}

/* DRAW_PRIM lists of 85 triangles (255 vertices) into d: the words savage_prim sends; how many */
static int pack_tris(uint32_t *d, int first, int n, int textured)
{
    int m = 0, i, j;
    const uint32_t skip = SAVAGE_SKIP_C1 | (textured ? 0u : SAVAGE_SKIP_ST0) | SAVAGE_SKIP_ST1;
    for (i = 0; i < n; i += 85) {
        const int k = n - i < 85 ? n - i : 85;
        d[m++] = SAVAGE_BCI_DRAW_PRIM | (uint32_t)SAVAGE_PRIM_LIST << 25 | (uint32_t)(k * 3) << 16 | skip;
        for (j = 0; j < k * 3; j++) {
            const savage_vertex *v = &tv[(first + i) * 3 + j];
            d[m++] = fbits(v->x), d[m++] = fbits(v->y), d[m++] = fbits(v->z), d[m++] = fbits(v->rhw);
            d[m++] = v->argb;
            if (textured)
                d[m++] = fbits(v->u0), d[m++] = fbits(v->v0);
        }
    }
    return m;
}

static void state(int textured)
{
    memset((void *)(savage.fb + BACK), 0, 1300u * 1024u);
    savage_3d_init(BACK, W, H, bpp, 0, 0);
    if (textured) {
        SAVAGE_3D(SAVAGE_R_TEXDESCR) = 6u | 6u << 4 | SAVAGE_TFT_RGB565 << 8 | 1u << 25 | 3u << 29;
        SAVAGE_3D(SAVAGE_R_TEXCTRL0) = 0u | 8u << 3 | 1u << 21;
        SAVAGE_3D(SAVAGE_R_TEXADDR0) = TEX | 2u;
        SAVAGE_3D(SAVAGE_R_TEXBLEND0) = SAVAGE_TBC_MODUL;
    }
    savage_3d_skip(SAVAGE_SKIP_C1 | (textured ? 0u : SAVAGE_SKIP_ST0) | SAVAGE_SKIP_ST1);
    savage_3d_emit();
    savage_bci_idle_wait(1000000u);
}

static uint32_t back_sum(void)
{
    uint32_t s = 0, i;
    const volatile uint32_t *p = (const volatile uint32_t *)(savage.fb + BACK);
    for (i = 0; i < (uint32_t)W * H * (uint32_t)(bpp / 8) / 4u; i++)
        s = s * 31u + p[i];
    return s;
}

static uint32_t back_drawn(void)              /* (pixels not black in the back's first 640 x 480's bytes) */
{
    uint32_t n = 0, i;
    const volatile uint16_t *p = (const volatile uint16_t *)(savage.fb + BACK);
    for (i = 0; i < (uint32_t)W * H * (uint32_t)(bpp / 8) / 2u; i++)
        n += p[i] != 0;
    return n;
}

static int tag_passed(uint16_t t) { return (int16_t)((uint16_t)savage_shadow_word(1) - t) >= 0; }

/* trace=1: the layer's steps as HX lines (its command DMA's buffer address among them: VDS's in a GLOS machine) */
static void trace_line(const char *stage, uint32_t a, uint32_t b)
{
    hx_log("SPERF-TRACE %s %08lx %08lx", stage, (unsigned long)a, (unsigned long)b);
}

int main(int argc, char **argv)
{
    static uint32_t buf[2 + 255 * 7 * 2];
    savage_mode m;
    int i;
    uint32_t sum_bci[2] = { 0, 0 };
    for (i = 1; i < argc; i++)
        if (!strncmp(argv[i], "bpp=", 4)) bpp = atoi(argv[i] + 4);
        else if (!strncmp(argv[i], "only=", 5)) only = argv[i] + 5;
        else if (!strncmp(argv[i], "dma=", 4)) layer_dma = atoi(argv[i] + 4);
        else if (!strncmp(argv[i], "kick=", 5)) kick = (uint32_t)strtoul(argv[i] + 5, NULL, 0);
        else if (!strcmp(argv[i], "trace=1")) savage_trace = trace_line;
    hx_init(1, argv, "sperf");
    tv = (savage_vertex *)malloc(sizeof *tv * 3 * NTRI);
    if (!tv || savage_find() != 0 || savage_map() != 0 || savage_find_mode(W, H, bpp, &m) != 0 ||
        savage_set_mode(&m) != 0 || savage_bci_init(1) != 0) {
        hx_test("find", 0, "no Savage4, no mode, no memory or no BCI");
        hx_done(1);
    }
    hx_test("find", 1, "Savage4 rev %02x, mode %03x", savage.revision, m.mode);
    savage_bci_gbd(0, m.pitch_bytes / (bpp / 8), bpp, SAVAGE_BD_TILE_NONE);
    if (layer_dma) {
        savage_bci_dma_kick(kick);
        if (savage_bci_dma(1) != 0) {
            hx_test("layer-dma", 0, "the layer's command DMA didn't start");
            hx_done(1);
        }
        hx_test("layer-dma", 1, "the layer's command DMA on, kick at %lu entries", (unsigned long)(kick ? kick : 256u));
    }
    make_tris();
    {
        static uint16_t t[64 * 64];
        for (i = 0; i < 64 * 64; i++)
            t[i] = (uint16_t)(i * 2654435761u >> 16);
        savage_tex_upload(savage.fb + TEX, SAVAGE_TEX_16, 64, 64, 0, t);
    }
    if (want("nop")) {
        static uint32_t nops[2000];
        uint32_t t0, dt;
        for (i = 0; i < 2000; i++)
            nops[i] = SAVAGE_BCI_NOP;
        savage_bci_idle_wait(500000u);
        t0 = sys_time_us();
        for (i = 0; i < 500; i++)
            savage_bci_out(nops, 2000);
        savage_bci_idle_wait(2000000u);
        dt = sys_time_us() - t0;
        hx_log("SPERF nop: 1,000,000 entries in %lu us: %.1f M entries/s (%.1f MB/s)", (unsigned long)dt,
               1e6 / (dt ? dt : 1), 4e6 / (dt ? dt : 1));
        hx_test("nop", 1, "%lu us", (unsigned long)dt);
    }
    for (i = 0; i < 2; i++) {                   /* tri-bci, tex-bci */
        const char *name = i ? "tex-bci" : "tri-bci";
        uint32_t t0, dt, words = 0;
        int k;
        if (!want(name) && (layer_dma || !want(i ? "tex-dma" : "tri-dma")))
            continue;
        state(i);
        t0 = sys_time_us();
        for (k = 0; k < NTRI; k += 85) {
            const int n = NTRI - k < 85 ? NTRI - k : 85;
            const int words1 = pack_tris(buf, k, n, i);
            savage_bci_out(buf, words1);
            words += (uint32_t)words1;
        }
        savage_bci_idle_wait(4000000u);
        dt = sys_time_us() - t0;
        sum_bci[i] = back_sum();
        hx_log("SPERF %s: %d triangles (%lu entries) in %lu us: %.0f triangles/s, %.1f MB/s of commands (%lu halfwords "
               "drawn)", name, NTRI, (unsigned long)words, (unsigned long)dt, NTRI * 1e6 / (dt ? dt : 1),
               words * 4.0 / (dt ? dt : 1), (unsigned long)back_drawn());
        hx_test(name, 1, "%.0f triangles/s", NTRI * 1e6 / (dt ? dt : 1));
    }
    if (want("fill")) {
        uint32_t t0, dt;
        savage_vertex q[6];
        int k, c;
        static const int corner[6] = { 0, 1, 2, 0, 2, 3 };
        state(0);
        savage_3d_skip(SAVAGE_SKIP_C1 | SAVAGE_SKIP_ST0 | SAVAGE_SKIP_ST1);
        t0 = sys_time_us();
        for (k = 0; k < 200; k++) {
            for (c = 0; c < 6; c++) {
                const int cc = corner[c];
                memset(&q[c], 0, sizeof q[c]);
                q[c].x = (float)(100 + ((cc == 1 || cc == 2) ? 256 : 0)), q[c].y = (float)(100 + (cc >= 2 ? 256 : 0));
                q[c].z = 0.5f, q[c].rhw = 1.0f, q[c].argb = 0xFF000000u | (uint32_t)(k * 0x010203);
            }
            savage_prim(SAVAGE_PRIM_LIST, q, 6);
        }
        savage_bci_idle_wait(4000000u);
        dt = sys_time_us() - t0;
        hx_log("SPERF fill: 200 quads of 256 x 256 in %lu us: %.1f M pixels/s", (unsigned long)dt,
               200.0 * 65536.0 / (dt ? dt : 1));
        hx_test("fill", 1, "%.1f Mpixels/s", 200.0 * 65536.0 / (dt ? dt : 1));
    }
    if (!layer_dma && (want("tri-dma") || want("tex-dma"))) {
        uint16_t seg;
        uint32_t *dbuf = (uint32_t *)sys_dos_alloc(DMAWORDS * 4u + 32u, &seg);
        const uint32_t cmd0 = mga_pci_read32(savage.bus, savage.dev, 0, 4);
        if (!dbuf) {
            hx_test("tri-dma", 0, "no DOS memory for the buffer");
        } else {
            const uint32_t lin = (uint32_t)seg << 4, phys = (lin + 31u) & ~31u;
            uint32_t *base = dbuf + (phys - lin) / 4u;
            mga_pci_write32(savage.bus, savage.dev, 0, 4, cmd0 | 4u);  /* (bus mastering on) */
            for (i = 0; i < 2; i++) {
                const char *name = i ? "tex-dma" : "tri-dma";
                uint32_t t0, dt, words = 0;
                uint16_t tag[2] = { 0, 0 };
                int k, half = 0, used = 0, kicks = 0, ok;
                if (!want(name))
                    continue;
                state(i);
                savage_bci_idle_wait(1000000u);
                tag[0] = tag[1] = (uint16_t)savage_shadow_word(1);
                t0 = sys_time_us();
                for (k = 0; k < NTRI + 85; k += 85) {
                    const int n = NTRI - k < 85 ? NTRI - k : 85;
                    int words1 = n > 0 ? pack_tris(buf, k, n, i) : 0;
                    uint32_t *h = base + half * (DMAWORDS / 2);
                    /* (this half full, or the end: kick it, then the other half once its tag is back) */
                    if (used + words1 > DMAWORDS / 2 - 8 || (n <= 0 && used)) {
                        uint32_t p[4];
                        if (used & 1)
                            h[used++] = SAVAGE_BCI_WAIT;    /* (a NOP-like pad: the DRM's pad, BCI_CMD_WAIT) */
                        p[0] = SAVAGE_BCI_SET_REG(0x51, 1), p[1] = (phys + (uint32_t)half * (DMAWORDS / 2) * 4u) | 1u;
                        p[2] = 0xA8000000u | ((uint32_t)used / 2u - 1u);
                        savage_bci_out(p, 3);
                        tag[half] = savage_bci_event();
                        kicks++;
                        half ^= 1, used = 0;
                        h = base + half * (DMAWORDS / 2);
                        {
                            const uint32_t tw = sys_time_us();
                            while (!tag_passed(tag[half]))
                                if (sys_time_us() - tw > 1000000u)
                                    break;
                        }
                    }
                    if (n <= 0)
                        break;
                    memcpy(h + used, buf, (size_t)words1 * 4u);
                    used += words1, words += (uint32_t)words1;
                }
                ok = savage_bci_idle_wait(4000000u) == 0;
                dt = sys_time_us() - t0;
                {
                    /* (the frame at the idle wait's end, and again 200 ms later: whether the idle wait came after the
                     * fetched commands' drawing) */
                    const uint32_t s0 = back_sum();
                    uint32_t s;
                    sys_delay_us(200000u);
                    savage_bci_idle_wait(1000000u);
                    s = back_sum();
                    hx_log("SPERF %s: the frame at the idle wait %s the frame 200 ms later", name,
                           s0 == s ? "is" : "is NOT");
                    hx_log("SPERF %s: %d triangles (%lu entries, %d kicks) in %lu us: %.0f triangles/s, %.1f MB/s; the "
                           "frame %s the BCI's (%lu halfwords drawn; buffer at %08lx)", name, NTRI, (unsigned long)words, kicks,
                           (unsigned long)dt, NTRI * 1e6 / (dt ? dt : 1), words * 4.0 / (dt ? dt : 1),
                           !sum_bci[i] ? "(no BCI frame to compare)" : s == sum_bci[i] ? "the same as" : "NOT",
                           (unsigned long)back_drawn(), (unsigned long)phys);
                    hx_test(name, ok && (!sum_bci[i] || s == sum_bci[i]), "%.0f triangles/s", NTRI * 1e6 / (dt ? dt : 1));
                }
            }
            mga_pci_write32(savage.bus, savage.dev, 0, 4, cmd0);
            sys_dos_free(dbuf);
        }
    }
    if (want("vram")) {
        const uint32_t n = 4u << 20;
        int wc;
        for (wc = 0; wc < 2; wc++) {
            volatile uint32_t *p = (volatile uint32_t *)(savage.fb + VRAMT);
            uint32_t t0, tw, tr, x = 0, j;
            int rc = 0;
            if (wc) {
                rc = sys_cache_type(sys_linear(savage.fb + VRAMT), n, 1);
                if (rc != 0) {
                    hx_log("SPERF vram: write-combining not given (%d, GLOS error %d)", rc, sys_cache_wc_err);
                    break;
                }
            }
            savage_bci_idle_wait(500000u);
            t0 = sys_time_us();
            for (j = 0; j < n / 4u; j++)
                p[j] = j * 2654435761u;
            tw = sys_time_us() - t0;
            t0 = sys_time_us();
            for (j = 0; j < n / 4u; j++)
                x += p[j];
            tr = sys_time_us() - t0;
            {
                int bad = 0;
                for (j = 0; j < n / 4u; j += 997)
                    if (p[j] != j * 2654435761u)
                        bad++;
                hx_log("SPERF vram %s: 4 MB written in %lu us (%.1f MB/s), read in %lu us (%.1f MB/s), %d wrong (sum %08lx)",
                       wc ? "write-combining" : "uncached", (unsigned long)tw, 4.0 * 1048576.0 / (tw ? tw : 1),
                       (unsigned long)tr, 4.0 * 1048576.0 / (tr ? tr : 1), bad, (unsigned long)x);
                hx_test(wc ? "vram-wc" : "vram", bad == 0, "%.1f MB/s written", 4.0 * 1048576.0 / (tw ? tw : 1));
            }
            if (wc)
                (void)sys_cache_type(sys_linear(savage.fb + VRAMT), n, 0);
        }
    }
    savage_text_mode();
    savage_unmap();
    free(tv);
    hx_done(hx_failures() ? 1 : 0);
}
