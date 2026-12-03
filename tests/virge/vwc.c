/* vwc.c - VWC: what the CPU's writes to the ViRGE's (or Trio3D's) frame buffer cost, for GLOS's write-combining
 * setting (docs/virge.md), as DWC does for the Radeon: run once as GLOS has the range (uncached) and once after
 * `glos mtrr lfb on`.
 *
 *   VWC [base=MB]
 *
 * In the card's megabytes 2 and 3 by default (a 4 MB card: past the 640x480x16 mode's frame, base=): 1 MB filled
 * with dwords, then with 16-bit words (a texture's or the LFB's stores), a 640 x 480 16-bit frame copied in from
 * memory row by row (an LFB blit), and 1 MB read back. Then what must still hold with combining on: the pattern read
 * back whole after a port read (an I/O instruction drains the CPU's write-combining buffers), and a CPU-written block
 * copied by the 2D engine right after the same (the engine must see the CPU's last bytes).
 * Lines: VWC-TIME (megabytes a second for each; the frame's milliseconds); HX-TEST readback, engine-sees. */
#include "hx.h"
#include "virge/virge.h"
#include "mga/sys.h"
#include <stdlib.h>
#include <string.h>

#define W 640
#define H 480

static uint32_t pat(uint32_t i) { return (i * 0x9E3779B1u) ^ (i >> 7) ^ 0xC3A55A3Cu; }

static void drain(void) { (void)sys_inb(0x3DA); }  /* (an I/O instruction: the write-combining buffers emptied) */

int main(int argc, char **argv)
{
    virge_mode m;
    uint32_t base = 2u << 20, n = 1u << 20, i, t0, us_d, us_w, us_r, us_f, bad = 0, sum = 0;
    volatile uint32_t *d;
    volatile uint16_t *w16;
    uint16_t *frame;
    int k, y;
    for (k = 1; k < argc; k++)
        if (!strncmp(argv[k], "base=", 5)) base = (uint32_t)atoi(argv[k] + 5) << 20;
    hx_init(1, argv, "vwc");
    if (virge_find() != 0 || virge_map() != 0 || virge_find_mode(W, H, 16, &m) != 0 || virge_set_mode(&m) != 0) {
        hx_test("init", 0, "no ViRGE or no 640x480x16 mode");
        hx_done(1);
    }
    if (base + (1u << 20) + 64u * (uint32_t)m.pitch_bytes > virge.vram_bytes) {
        hx_test("init", 0, "base %lu MB leaves no room in %lu KB", (unsigned long)(base >> 20),
                (unsigned long)(virge.vram_bytes >> 10));
        virge_text_mode();
        virge_unmap();
        hx_done(1);
    }
    frame = malloc(W * H * 2);
    if (!frame)
        hx_done(1);
    for (i = 0; i < W * H; i++)
        frame[i] = (uint16_t)pat(i);
    d = (volatile uint32_t *)(virge.fb + base);
    w16 = (volatile uint16_t *)(virge.fb + base);
    virge_sync(1000000);
    /* (each three times, the best: a timer interrupt or a job of GLOS's in one of them) */
    us_d = us_w = us_r = us_f = 0xFFFFFFFFu;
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
            memcpy((void *)(virge.fb + base + (uint32_t)y * m.pitch_bytes), frame + y * W, W * 2);
        drain();
        t0 = sys_time_us() - t0;
        if (t0 < us_f) us_f = t0;
        t0 = sys_time_us();
        for (i = 0; i < n / 4; i++)
            sum += d[i];
        t0 = sys_time_us() - t0;
        if (t0 < us_r) us_r = t0;
    }
    hx_log("VWC-TIME dword fill %lu MB/s, 16-bit stores %lu MB/s, read %lu MB/s (1 MB each); a 640x480x16 frame copied in "
           "%lu.%lu ms (sum %08lx)", (unsigned long)(n / (us_d ? us_d : 1)), (unsigned long)(n / (us_w ? us_w : 1)),
           (unsigned long)(n / (us_r ? us_r : 1)), (unsigned long)(us_f / 1000u), (unsigned long)(us_f / 100u % 10u),
           (unsigned long)sum);
    /* The pattern whole after the drain. */
    for (i = 0; i < n / 4; i++)
        d[i] = pat(i);
    drain();
    for (i = 0; i < n / 4; i++)
        bad += d[i] != pat(i);
    hx_test("readback", bad == 0, "%lu of %lu dwords differ after the drain", (unsigned long)bad, (unsigned long)(n / 4));
    /* A block written by the CPU, then copied by the engine at once: the copy must hold the CPU's bytes. */
    {
        uint32_t off_s = base, off_d = base + (1u << 20), wrong = 0;
        int trial;
        for (trial = 0; trial < 20; trial++) {
            volatile uint16_t *s = (volatile uint16_t *)(virge.fb + off_s), *q = (volatile uint16_t *)(virge.fb + off_d);
            for (i = 0; i < 64u * 64u; i++)
                s[(i / 64u) * (uint32_t)(m.pitch_bytes / 2) + (i % 64u)] = (uint16_t)(pat(i + (uint32_t)trial * 7919u));
            drain();
            virge_set_target(off_d, m.pitch_bytes, 16);
            virge_set_clip(0, 0, W, H);
            virge_copy_from(off_s, m.pitch_bytes, 0, 0, 0, 0, 64, 64);
            virge_sync(1000000);
            for (i = 0; i < 64u * 64u; i++)
                wrong += q[(i / 64u) * (uint32_t)(m.pitch_bytes / 2) + (i % 64u)] !=
                         (uint16_t)(pat(i + (uint32_t)trial * 7919u));
        }
        hx_test("engine-sees", wrong == 0, "%lu of %lu pixels of 20 engine copies differ from what the CPU had just "
                "written", (unsigned long)wrong, 20ul * 64 * 64);
    }
    virge_text_mode();
    virge_unmap();
    hx_done(hx_failures() ? 1 : 0);
}
