/* drk0.c - DRK0: the NV34's own 3D class, Rankine (0x0697), first triangle (docs/nv30.md, the FX plan's FX3).
 * nouveau's NV34 context image loaded, Rankine set up as Mesa's nv30 driver sets it up (tnt2_rankine_init), a pass-
 * through vertex program (Mesa's software-transform path's: one MOV an attribute; window coordinates, ENGINE 0x103)
 * and a one-instruction fragment program (the colour), then DCEL0's triangle (red at 100,100, green at 500,120, blue
 * at 300,400, GL window coordinates, y up) on a black 640x480x32 screen, the vertices inline (VERTEX_DATA).
 * Checked by reading the screen back: coverage against the triangle's edges, the colour near each corner, traps,
 * and whether PGRAPH took the context image (CTX_CONTROL's valid bit after the first methods).
 *
 *   DRK0
 *
 * On the NV43 (docs/nv40.md, C4) the same triangle through Curie (0x4097): nouveau's NV40 context program and image,
 * Mesa's NV40 pass-through vertex program words (outputs HPOS 0, COL0 1) with VP_ATTRIB_EN/VP_RESULT_EN, FP_CONTROL's
 * NV40 count; the context checked at 0x40032C.
 *
 * HX-TEST lines: map, mode, accel, rankine, ctx, clear, tri, coverage, colours. */
#include "hx.h"
#include "mga/hal.h"
#include "mga/sys.h"
#include "nvidia/tnt2.h"
#include <stdio.h>
#include <string.h>

#define W 640
#define H 480

static int trap_ok(const char *name)
{
    uint32_t a, d, i = tnt2_3d_trap(&a, &d);
    if (i)
        hx_test(name, 0, "PGRAPH_INTR %08lx: trapped %08lx (subchannel %lu, method %03lx), data %08lx",
                (unsigned long)i, (unsigned long)a, (unsigned long)((a >> 16) & 7), (unsigned long)(a & 0x1FFC),
                (unsigned long)d);
    return i == 0;
}

static double edge(double ax, double ay, double bx, double by, double px, double py)
{
    return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

int main(int argc, char **argv)
{
    /* x, y, z, w (window coordinates: y counted from the top here, as the render target's rows), r, g, b, a */
    static const float tv[3][8] = { { 100, H - 100, 0.5f, 1, 1, 0, 0, 1 }, { 500, H - 120, 0.5f, 1, 0, 1, 0, 1 },
                                    { 300, H - 400, 0.5f, 1, 0, 0, 1, 1 } };
    /* a[0] -> HPOS, a[1] -> COL0 (the last): Mesa's nv30_draw.c pass-through words */
    static const uint32_t vp[8] = { 0x001f38d8, 0x0080001b, 0x0836106c, 0x2000f800,
                                    0x001f38d8, 0x0080021b, 0x0836106c, 0x2000f80d };
    /* the NV40's: MOV o[out], a[attr] as Mesa's nv30_draw.c sends it on Curie (o[HPOS] 0 <- a0, o[COL0] 1 <- a1) */
    static const uint32_t vp40[8] = { 0x401f9c6c, 0x0040000d, 0x8106c083, 0x6041ff80,
                                      0x401f9c6c, 0x0040010d, 0x8106c083, 0x6041ff85 };
    /* MOV H0, f[COL0] (the end), then Mesa's closing instruction */
    static const uint32_t fp[8] = { 0x01003e81, 0x1c9dc801, 0x0001c801, 0x0001c801, 0x00000001, 0, 0, 0 };
    static const int comps[2] = { 4, 4 };
    mga_vbe_mode m;
    int pitch_px = 0, x, y, want = 0, got = 0, extra = 0, missing = 0, i;
    uint32_t zoff, fpoff, ctl, user;
    const char *why;
    volatile uint32_t *fb;
    hx_init(1, argv, "drk0");
    (void)argc;
    if (tnt2_find() != 0 || tnt2_map() != 0 || (tnt2.arch != 30 && tnt2.arch != 40)) {
        hx_test("map", 0, "no NV34 or NV43");
        hx_done(1);
    }
    hx_test("map", 1, "%s, %lu MB", tnt2.name, (unsigned long)(tnt2.fb_size >> 20));
    if (vbe_find_mode(W, H, 32, &m) != 0 || vbe_set_mode(&m, 0, &pitch_px) != 0) {
        hx_test("mode", 0, "no 640x480x32 mode");
        hx_done(1);
    }
    hx_test("mode", 1, "mode %03x, pitch %d bytes", m.mode, pitch_px * 4);
    if (tnt2_accel_init() != 0) {
        vbe_set_text_mode();
        hx_test("accel", 0, "the ring never started");
        hx_done(1);
    }
    hx_test("accel", 1, "the ring started");
    tnt2_set_target(0, pitch_px * 4, 32);
    tnt2_set_clip(0, 0, W, H);
    tnt2_fill(0, 0, W, H, 0);
    tnt2_sync(1000000);
    if (tnt2_rankine_init(&why) != 0 || !trap_ok("rankine")) {
        hx_test("rankine", 0, "%s", why);
        ctl = tnt2_rankine_ctx_status(&user);
        hx_log("DRK0 ctx_control=%08lx ctx_user=%08lx", (unsigned long)ctl, (unsigned long)user);
        goto out;
    }
    if (tnt2.arch == 40) {
        uint32_t r[6];
        tnt2_curie_ctx_regs(r);
        hx_test("rankine", 1, "0x4097 (Curie) on subchannel 7, Mesa's NV40 set-up");
        hx_test("ctx", r[0] == 0x01004000u, "0x40032C %08lx (loaded at the image), next %08lx, intr %08lx",
                (unsigned long)r[0], (unsigned long)r[1], (unsigned long)r[2]);
    } else {
    hx_test("rankine", 1, "0x0697 on subchannel 7, Mesa's NV3x set-up");
    ctl = tnt2_rankine_ctx_status(&user);
    hx_test("ctx", (ctl & 0x00010000u) != 0, "CTX_CONTROL %08lx (bit 16, valid: the image loaded), CTX_USER %08lx",
            (unsigned long)ctl, (unsigned long)user);
    }

    /* The depth buffer after the screen (64-byte aligned); the fragment program after it */
    zoff = ((uint32_t)pitch_px * 4u * H + 4095u) & ~4095u;
    fpoff = zoff + (((uint32_t)pitch_px * 4u * H + 4095u) & ~4095u);
    tnt2_rankine_target(0, zoff, pitch_px * 4, W, H, 32);
    tnt2_rankine_vprog(tnt2.arch == 40 ? vp40 : vp, 2, 0x103);
    if (tnt2.arch == 40)
        tnt2_curie_vp_io(0x3, 0x1);                     /* (a0, a1 read; COL0 written: HPOS needs no bit) */
    tnt2_rankine_fprog(fpoff, fp, 2, 2, 0);
    tnt2_rankine_layout(2, comps);
    tnt2_rankine_clear(0x00000000, 0xFFFFFF00, 0x03 | 0xF0);
    if (tnt2_sync(1000000) != 0 || !trap_ok("clear")) {
        hx_test("clear", 0, "the engine didn't go idle, or trapped");
        goto out;
    }
    hx_test("clear", 1, "colour and depth cleared, nothing trapped");
    tnt2_rankine_tris(&tv[0][0], 3, 8);
    if (tnt2_sync(1000000) != 0 || !trap_ok("tri")) {
        hx_test("tri", 0, "the engine didn't go idle, or trapped");
        goto out;
    }
    hx_test("tri", 1, "drawn, nothing trapped");

    /* Coverage: pixel centres inside the triangle against non-black pixels. */
    fb = (volatile uint32_t *)tnt2_fb;
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++) {
            double px = x + 0.5, py = y + 0.5;
            double e0 = edge(tv[0][0], tv[0][1], tv[1][0], tv[1][1], px, py);
            double e1 = edge(tv[1][0], tv[1][1], tv[2][0], tv[2][1], px, py);
            double e2 = edge(tv[2][0], tv[2][1], tv[0][0], tv[0][1], px, py);
            int in = (e0 > 1.0 && e1 > 1.0 && e2 > 1.0) || (e0 < -1.0 && e1 < -1.0 && e2 < -1.0);
            int out = (e0 > -1.0 && e0 < 1.0) || (e1 > -1.0 && e1 < 1.0) || (e2 > -1.0 && e2 < 1.0);
            int lit = (fb[y * pitch_px + x] & 0xFFFFFFu) != 0;
            if (out && !in)
                continue;                               /* (on an edge: either is fine) */
            want += in;
            got += in && lit;
            extra += !in && lit;
            missing += in && !lit;
        }
    hx_test("coverage", want > 50000 && missing < want / 200 && extra < want / 200,
            "%d pixels drawn of %d expected: %d outside, %d missing", got, want, extra, missing);
    {
        /* Near each corner, its colour should lead (X8R8G8B8). */
        static const int cx[3] = { 130, 470, 300 }, cy[3] = { 108, 125, 370 };
        char line[200];
        int n = 0, ok = 1;
        for (i = 0; i < 3; i++) {
            uint32_t p = fb[(H - cy[i]) * pitch_px + cx[i]];
            int r = (int)(p >> 16) & 255, g = (int)(p >> 8) & 255, b = (int)p & 255;
            int lead = i == 0 ? r > 2 * g && r > 2 * b : i == 1 ? g > 2 * r && g > 2 * b : b > 2 * r && b > 2 * g;
            ok &= lead;
            n += sprintf(line + n, "%s at %d,%d: %06lx; ", i == 0 ? "red" : i == 1 ? "green" : "blue", cx[i], cy[i],
                         (unsigned long)(p & 0xFFFFFFu));
        }
        hx_test("colours", ok, "%s", line);
    }
out:
    tnt2_sync(1000000);
    vbe_set_text_mode();
    hx_done(0);
    return 0;
}
