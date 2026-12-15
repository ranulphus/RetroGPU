/* siswc.c - SISWC: what the CPU's writes to the SiS 6326's video memory cost, and whether what must hold with
 * write-combining on does (docs/sis6326.md, SI6), VWC's and DWC's twin for GLOS's write-combining setting: run once as
 * GLOS has the range and once after `MTRR LFB ON`.
 *
 *   SISWC
 *
 * In a 640x480x16 mode, in the low 4 MB at 2 MB (what the 2D engine, the display and the 3D engine's writes reach)
 * and in the upper 4 MB at 6 MB (DOS-GL's textures, through the 8 MB window): 1 MB filled with dwords, then with
 * 16-bit words (a texture's or the LFB's stores), a 640 x 480 16-bit frame copied in row by row (an LFB blit), 1 MB
 * read back; each three times, the best. Then what must still hold with combining on:
 *   readback     the pattern read back whole after a port read (an I/O instruction drains the CPU's write-combining
 *                buffers), in both places;
 *   engine-sees  a block the CPU has just written copied by the 2D engine at once, 20 times: the copy holds the CPU's
 *                last bytes;
 *   tex-sees     a 64 x 64 texture in the upper 4 MB written by the CPU in one colour, then drawn by the 3D engine at
 *                once (REPLACE, NEAREST, the texture cache cleared as DOS-GL's uploads do), 20 colours in turn: every
 *                pixel the colour just written.
 * Lines: SISWC-TIME (MB a second; the frame's milliseconds), SISWC-MTRR (the CPU's variable ranges, where readable);
 * HX-TEST readback-low, readback-high, engine-sees, tex-sees. Writes: the low 4 MB from 2 MB to 3.1 MB, the upper
 * 4 MB from 6 MB to 7 MB, the screen; everything put back at the end (test "restore"). */
#include "hx.h"
#include "sisrun.h"
#include "sis6326/regs_sis6326.h"
#include "mga/sys.h"
#include "mga/mtrr.h"
#include <stdlib.h>
#include <string.h>

#define W 640
#define H 480
#define MB (1u << 20)

static uint32_t pat(uint32_t i) { return (i * 0x9E3779B1u) ^ (i >> 7) ^ 0xC3A55A3Cu; }

static void drain(void) { (void)sys_inb(0x3DA); }  /* (an I/O instruction: the write-combining buffers emptied) */

static void timing(const char *where, uint32_t base, int pitch, const uint16_t *frame)
{
    const uint32_t n = MB;
    volatile uint32_t *d = (volatile uint32_t *)(sis.fb + base);
    volatile uint16_t *w16 = (volatile uint16_t *)(sis.fb + base);
    uint32_t i, t0, us_d = ~0u, us_w = ~0u, us_r = ~0u, us_f = ~0u, sum = 0;
    int k, y;
    for (k = 0; k < 3; k++) {
        t0 = sys_time_us();
        for (i = 0; i < n / 4; i++)
            d[i] = pat(i);
        drain();
        t0 = sys_time_us() - t0;
        if (t0 < us_d) us_d = t0;
        t0 = sys_time_us();
        for (i = 0; i < n / 2; i++)
            w16[i] = (uint16_t)i;
        drain();
        t0 = sys_time_us() - t0;
        if (t0 < us_w) us_w = t0;
        t0 = sys_time_us();
        for (y = 0; y < H; y++)
            memcpy((void *)(sis.fb + base + (uint32_t)y * (uint32_t)pitch), frame + y * W, W * 2);
        drain();
        t0 = sys_time_us() - t0;
        if (t0 < us_f) us_f = t0;
        t0 = sys_time_us();
        for (i = 0; i < n / 4; i++)
            sum += d[i];
        t0 = sys_time_us() - t0;
        if (t0 < us_r) us_r = t0;
    }
    hx_log("SISWC-TIME %s (%06lx): dword fill %lu MB/s, 16-bit stores %lu MB/s, read %lu MB/s (1 MB each); a 640x480x16 "
           "frame copied in %lu.%lu ms (sum %08lx)", where, (unsigned long)base, (unsigned long)(n / (us_d ? us_d : 1)),
           (unsigned long)(n / (us_w ? us_w : 1)), (unsigned long)(n / (us_r ? us_r : 1)),
           (unsigned long)(us_f / 1000u), (unsigned long)(us_f / 100u % 10u), (unsigned long)sum);
}

static void readback(const char *test, uint32_t base)
{
    volatile uint32_t *d = (volatile uint32_t *)(sis.fb + base);
    uint32_t i, bad = 0;
    for (i = 0; i < MB / 4; i++)
        d[i] = pat(i ^ 0x5555u);
    drain();
    for (i = 0; i < MB / 4; i++)
        bad += d[i] != pat(i ^ 0x5555u);
    hx_test(test, bad == 0, "%lu of %lu dwords at %06lx differ after the drain", (unsigned long)bad,
            (unsigned long)(MB / 4), (unsigned long)base);
}

int main(int argc, char **argv)
{
    sis_mode m;
    uint16_t *frame;
    uint32_t i;
    (void)argc;
    sisrun_init(argv, "SISWC", "SISWC.TXT");
    if (sisrun_open() < 0)
        return 1;
    if (sisrun_mode(W, H, 16, &m) < 0) {
        sisrun_close();
        return 1;
    }
    if (!(frame = malloc(W * H * 2))) {
        sisrun_close();
        return 1;
    }
    for (i = 0; i < W * H; i++)
        frame[i] = (uint16_t)pat(i);
    {   /* (the CPU's variable ranges, where this program may read them: under GLOS it may not, said so) */
        unsigned bits;
        if (sys_cpu_ring0() && sys_cpu_mtrr(&bits)) {
            const uint64_t cap = sys_rdmsr(MTRR_MSR_CAP);
            unsigned k;
            for (k = 0; k < (unsigned)(cap & 0xFF) && k < 8; k++) {
                const uint64_t b = sys_rdmsr(MTRR_MSR_PHYSBASE0 + 2u * k), mk = sys_rdmsr(MTRR_MSR_PHYSBASE0 + 2u * k + 1u);
                if (mk & MTRR_MASK_VALID)
                    hx_log("SISWC-MTRR %u base %08lx type %u mask %08lx", k, (unsigned long)(b & ~0xFFFull),
                           (unsigned)(b & 0xFF), (unsigned long)(mk & ~0xFFFull));
            }
        } else
            hx_log("SISWC-MTRR not readable here (ring 3: GLOS's MTRR command says)");
    }
    sisrun_step("times in the low 4 MB (2 MB) and, through the 8 MB window, the upper (6 MB)");
    (void)sis_sync(2000000);
    timing("low", 2 * MB, m.pitch_bytes, frame);
    if (sis_open_upper())
        timing("high", 6 * MB, m.pitch_bytes, frame);
    sisrun_step("readback after a port read, both places");
    readback("readback-low", 2 * MB);
    if (sis_open_upper())
        readback("readback-high", 6 * MB);
    sisrun_step("engine-sees: 20 blocks written by the CPU, copied by the 2D engine at once");
    {
        const uint32_t off_s = 2 * MB, off_d = 3 * MB;
        const uint32_t pw = (uint32_t)m.pitch_bytes / 2u;
        uint32_t wrong = 0;
        int trial;
        for (trial = 0; trial < 20 && !sis_dead; trial++) {
            volatile uint16_t *s = (volatile uint16_t *)(sis.fb + off_s), *q = (volatile uint16_t *)(sis.fb + off_d);
            for (i = 0; i < 64u * 64u; i++)
                s[(i / 64u) * pw + (i % 64u)] = (uint16_t)pat(i + (uint32_t)trial * 7919u);
            drain();
            sis_set_target(off_d, m.pitch_bytes, 16);
            sis_set_clip(0, 0, W, H);
            sis_copy_from(off_s, m.pitch_bytes, 0, 0, 0, 0, 64, 64);
            (void)sis_sync(1000000);
            for (i = 0; i < 64u * 64u; i++)
                wrong += q[(i / 64u) * pw + (i % 64u)] != (uint16_t)pat(i + (uint32_t)trial * 7919u);
        }
        hx_test("engine-sees", wrong == 0 && !sis_dead, "%lu of %lu pixels of 20 engine copies differ from what the "
                "CPU had just written", (unsigned long)wrong, 20ul * 64 * 64);
    }
    if (sis_open_upper() && !sis_dead) {
        sis_texture t;
        uint16_t *tx = malloc(64 * 64 * 2);
        uint32_t wrong = 0;
        int trial, x, y;
        sisrun_step("tex-sees: 20 textures written by the CPU in the upper 4 MB, drawn by the 3D engine at once");
        if (!tx || sis_3d_begin() < 0) {
            hx_test("tex-sees", 0, "no memory, or the 3D engine didn't start");
        } else {
            memset(&t, 0, sizeof t);
            t.base = 6 * MB, t.fmt = SIS_TEX_RGB565, t.lw = t.lh = 6, t.levels = 1, t.min_filter = SIS_MIN_NEAREST;
            t.wrap_u = t.wrap_v = SIS_WRAP_REPEAT, t.env = SIS_ENV_REPLACE;
            sis_3d_target(0, m.pitch_bytes, 16, W, H);
            for (trial = 0; trial < 20 && !sis_dead; trial++) {
                const uint16_t c = (uint16_t)(pat((uint32_t)trial) | 0x0821u);     /* (never 0: black is not drawn) */
                static const float q[2][3][2] = { { { 8, 8 }, { 136, 8 }, { 8, 136 } }, { { 136, 8 }, { 136, 136 }, { 8, 136 } } };
                int h, j;
                for (i = 0; i < 64u * 64u; i++)
                    tx[i] = c;
                if (sis_tex_load(&t, 0, tx) < 0)
                    break;
                sis_3d_tex_written();
                sis_3d_texture(&t);
                for (h = 0; h < 2; h++) {
                    sis_vertex v[3];
                    for (j = 0; j < 3; j++) {
                        memset(&v[j], 0, sizeof v[j]);
                        v[j].x = q[h][j][0], v[j].y = q[h][j][1], v[j].z = 0.5f, v[j].w = 1;
                        v[j].argb = 0xFFFFFFFFu, v[j].fs = 0xFF000000u;
                        v[j].u = (q[h][j][0] - 8) / 128.0f, v[j].v = (q[h][j][1] - 8) / 128.0f;
                    }
                    (void)sis_tri(&v[0], &v[1], &v[2]);
                }
                (void)sis_sync(1000000);
                for (y = 12; y < 132; y++)      /* (inside the quad's edges) */
                    for (x = 12; x < 132; x++)
                        wrong += *(volatile uint16_t *)(sis.fb + (uint32_t)y * (uint32_t)m.pitch_bytes + (uint32_t)x * 2u) != c;
            }
            hx_test("tex-sees", wrong == 0 && !sis_dead, "%lu of %lu pixels of 20 quads differ from the colour the "
                    "CPU had just written into the texture", (unsigned long)wrong, 20ul * 120 * 120);
            sis_3d_end();
        }
        free(tx);
    }
    free(frame);
    sisrun_close();
    return 0;
}
