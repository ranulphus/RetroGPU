/* dtcl2.c - DTCL2: the R200 family's transform engine's first triangles (the R200 T&L plan's RT1, docs/radeon.md), on
 * the RV280 (Radeon 9200). DTCL0's scene (DTRI0's three overlapping triangles in object coordinates, taken to the
 * window by the chip) drawn through the layer's engine API, which on an R200 is r200tcl.c: the matrix, the viewport,
 * the guard band, DOS-GL's engine vertex (x, y, z, w, the ARGB dword; 5 dwords, interleaved, in video memory) as one
 * array per attribute (3D_LOAD_VBPNTR), then 3D_DRAW_VBUF_2, or with idx=N an indexed draw by r200tcl.c's mode N
 * (0 DRAW_INDX_2 + INDX_BUFFER from video memory, 1 the R100's DRAW_INDX with inline indices, 2 RNDR_GEN_INDX_PRIM).
 * The frame is compared with the vertices taken through the same matrix in doubles, as DTCL0 does.
 *
 *   DTCL2 [rot=DEG] [idx=0|1|2] [alt=N] [perf=N] [va=KB] [ixs] [nocheck]
 *
 * va=KB (D6, 2026-12-07): the vertices in the command processor's area in system memory (radeon_cp_varea, KB of it,
 * fetched through the GART) instead of video memory; ixs with it: idx=0's index ring there too (r200_tcl_index_sys).
 * DOS-GL forced to both on the P3's RV280 hung its engine past a reset: these take one at a time.
 *
 * perf=N, after the checks (the plan's RT5): a 64 x 64 grid of small triangles (7,938, as a list from an array)
 * drawn N times by the engine (DTCL2-PERF: vertices a second), then N x 100 indexed draws of 300 indices each with
 * its own matrix, as Fifth Wheel's chunks come (DTCL2-DRAWS: draws a second).
 *
 * alt=N (the plan's RT2): triangles 0 and 2 by the engine, triangle 1 by the window-space path (tri.c's, which turns
 * the engine off; r200tcl.c turns it on again), the frame drawn N times, so the shared layout registers switch back
 * and forth 2N times in one frame.
 * nocheck: draw only (a mode the chip may not take: the frame and RBBM_STATUS are said, no pass or fail).
 * Needs the command processor. */
#include "hx.h"
#include "radeon/radeon.h"
#include "radeon/regs3d_radeon.h"
#include "radeon/regs_radeon.h"
#include "mga/sys.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 640
#define H 480
#define BASE (16u << 20)

typedef struct { double x, y, z; double r, g, b; } V;

static const V win[3][3] = {        /* DTRI0's triangles, in the window (y down, z 0..1) */
    { { 100.1875, 100.3125, 0.5, 255, 0, 0 }, { 500.4375, 120.0625, 0.5, 0, 255, 0 }, { 300.5625, 400.6875, 0.5, 0, 0, 255 } },
    { { 200.3125, 150.1875, 0.25, 255, 255, 255 }, { 450.0625, 160.5625, 0.25, 255, 255, 255 }, { 320.6875, 350.4375, 0.25, 255, 255, 255 } },
    { { 150.5625, 300.0625, 0.75, 255, 255, 0 }, { 250.1875, 50.4375, 0.75, 255, 255, 0 }, { 400.3125, 380.5625, 0.75, 255, 255, 0 } },
};
static V tris[3][3];                /* the reference's triangles: the object's taken through the matrix */
static double M[4][4];              /* model-view-projection, rows: clip = M x object */

static double edge(double ax, double ay, double bx, double by, double px, double py)
{
    return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

static int inside(const V *t, double px, double py, double l[3])
{
    double area = edge(t[0].x, t[0].y, t[1].x, t[1].y, t[2].x, t[2].y), e0, e1, e2;
    if (area == 0)
        return 0;
    e0 = edge(t[1].x, t[1].y, t[2].x, t[2].y, px, py) / area;
    e1 = edge(t[2].x, t[2].y, t[0].x, t[0].y, px, py) / area;
    e2 = edge(t[0].x, t[0].y, t[1].x, t[1].y, px, py) / area;
    l[0] = e0, l[1] = e1, l[2] = e2;
    return e0 >= 0 && e1 >= 0 && e2 >= 0;
}

static signed char *who;
static uint16_t *zref;

static void reference(double off)
{
    int x, y, k;
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++)
            who[y * W + x] = -1, zref[y * W + x] = 0xFFFF;
    for (k = 0; k < 3; k++)
        for (y = 0; y < H; y++)
            for (x = 0; x < W; x++) {
                double l[3];
                uint16_t z;
                if (!inside(tris[k], x + off, y + off, l))
                    continue;
                z = (uint16_t)((l[0] * tris[k][0].z + l[1] * tris[k][1].z + l[2] * tris[k][2].z) * 65535.0);
                if (z < zref[y * W + x])
                    zref[y * W + x] = z, who[y * W + x] = (signed char)k;
            }
}

static uint32_t fb(float f)
{
    union { float f; uint32_t u; } v;
    v.f = f;
    return v.u;
}

static void mat_mul(double r[4][4], double a[4][4], double b[4][4])
{
    double t[4][4];
    int i, j, k;
    for (i = 0; i < 4; i++)
        for (j = 0; j < 4; j++) {
            t[i][j] = 0;
            for (k = 0; k < 4; k++)
                t[i][j] += a[i][k] * b[k][j];
        }
    memcpy(r, t, sizeof t);
}

int main(int argc, char **argv)
{
    radeon_mode m;
    uint32_t zoff, coff, aoff, vbase;
    int va_kb = 0, ixs = 0;
    double rot = 0, P[4][4], R[4][4], obj[3][3][4];
    int idx = -1, nocheck = 0, alt = 0, perf = 0, k, i, j, x, y, cov_half = 0, cov_whole = 0, worst = 0, wrong_winner = 0, drawn = 0, hist[256];
    volatile uint32_t *arr;
    char where[96] = "";
    for (i = 1; i < argc; i++)
        if (!strncmp(argv[i], "rot=", 4)) rot = atof(argv[i] + 4);
        else if (!strncmp(argv[i], "idx=", 4)) idx = atoi(argv[i] + 4);
        else if (!strcmp(argv[i], "nocheck")) nocheck = 1;
        else if (!strncmp(argv[i], "alt=", 4)) alt = atoi(argv[i] + 4);
        else if (!strncmp(argv[i], "perf=", 5)) perf = atoi(argv[i] + 5);
        else if (!strncmp(argv[i], "va=", 3)) va_kb = atoi(argv[i] + 3);
        else if (!strcmp(argv[i], "ixs")) ixs = 1;
    hx_init(1, argv, "dtcl2");
    if (radeon_find() < 0 || radeon_map() < 0) {
        hx_test("map", 0, "no Radeon mapped");
        hx_done(1);
    }
    hx_test("map", 1, "%s %04x, %u KB", radeon.name, radeon.device_id, (unsigned)(radeon.vram_bytes >> 10));
    if (!(radeon.flags & RADEON_R200)) {
        hx_test("r200", 0, "not an R200-family chip");
        hx_done(1);
    }
    if (radeon_find_mode(W, H, 16, &m) < 0 || radeon_set_mode(&m) < 0) {
        hx_test("mode", 0, "no 640x480x16 mode");
        hx_done(1);
    }
    coff = BASE;
    zoff = BASE + (((uint32_t)m.pitch_bytes * H + 4095u) & ~4095u);
    aoff = zoff + (((uint32_t)m.pitch_bytes * H + 4095u) & ~4095u);
    radeon_set_start(coff);
    radeon_set_target(coff, m.pitch_bytes, 16);
    radeon_set_clip(0, 0, W, H);
    radeon_fill(0, 0, W, H, 0);
    radeon_set_target(zoff, m.pitch_bytes, 16);
    radeon_fill(0, 0, W, H, 0xFFFF);
    radeon_sync(1000000);
    radeon_cp_varea_want = va_kb > 0 && va_kb <= 1024 ? (uint32_t)va_kb * 1024u : 0u;
    if (radeon_cp_init(NULL, 65536u) != 0) {
        hx_test("cp", 0, "the command processor did not start");
        hx_done(1);
    }

    /* The matrix: the window's coordinates from DTRI0's (y down, z 0..1) as clip coordinates (orthographic), turned
     * about the screen's centre by rot first. */
    memset(P, 0, sizeof P);
    P[0][0] = 2.0 / W, P[0][3] = -1;
    P[1][1] = -2.0 / H, P[1][3] = 1;
    P[2][2] = 2, P[2][3] = -1;
    P[3][3] = 1;
    memset(R, 0, sizeof R);
    {
        double c = cos(rot * 3.14159265358979 / 180), s = sin(rot * 3.14159265358979 / 180);
        R[0][0] = c, R[0][1] = -s, R[0][3] = W / 2.0 - c * W / 2.0 + s * H / 2.0;
        R[1][0] = s, R[1][1] = c, R[1][3] = H / 2.0 - s * W / 2.0 - c * H / 2.0;
        R[2][2] = 1, R[3][3] = 1;
    }
    mat_mul(M, P, R);
    for (k = 0; k < 3; k++)
        for (i = 0; i < 3; i++) {
            /* The object's vertex: DTRI0's window position turned back by -rot (which the matrix undoes). */
            double c = cos(rot * 3.14159265358979 / 180), s = sin(rot * 3.14159265358979 / 180);
            double dx = win[k][i].x - W / 2.0, dy = win[k][i].y - H / 2.0;
            obj[k][i][0] = c * dx + s * dy + W / 2.0;
            obj[k][i][1] = -s * dx + c * dy + H / 2.0;
            obj[k][i][2] = win[k][i].z;
            obj[k][i][3] = 1;
        }
    for (k = 0; k < 3; k++)
        for (i = 0; i < 3; i++) {
            double c4[4];
            for (j = 0; j < 4; j++)
                c4[j] = M[j][0] * obj[k][i][0] + M[j][1] * obj[k][i][1] + M[j][2] * obj[k][i][2] + M[j][3] * obj[k][i][3];
            tris[k][i] = win[k][i];
            tris[k][i].x = (c4[0] / c4[3]) * W / 2.0 + W / 2.0;
            tris[k][i].y = -(c4[1] / c4[3]) * H / 2.0 + H / 2.0;
            tris[k][i].z = (c4[2] / c4[3]) * 0.5 + 0.5;
        }

    /* The vertices in video memory as DOS-GL's engine path packs them (tnl_pack): x, y, z, w and the ARGB dword; with
     * va= in the system-memory area (vbase: their address in the chip's space either way) */
    if (va_kb > 0) {
        if (!radeon_cp_varea) {
            hx_test("varea", 0, "no system-memory area (asked %d KB)", va_kb);
            hx_done(1);
        }
        hx_log("DTCL2-VA area of %lu bytes at chip address %08lx", (unsigned long)radeon_cp_varea_bytes,
               (unsigned long)radeon_cp_varea_gart);
        arr = (volatile uint32_t *)radeon_cp_varea;
        vbase = radeon_cp_varea_gart;
    } else {
        arr = (volatile uint32_t *)(radeon.fb + aoff);
        vbase = radeon.fb_location + aoff;
    }
    for (k = 0; k < 3; k++)
        for (i = 0; i < 3; i++) {
            volatile uint32_t *v = arr + (k * 3 + i) * 5;
            v[0] = fb((float)obj[k][i][0]), v[1] = fb((float)obj[k][i][1]), v[2] = fb((float)obj[k][i][2]);
            v[3] = fb(1.0f);
            v[4] = 0xFF000000u | (uint32_t)win[k][i].r << 16 | (uint32_t)win[k][i].g << 8 | (uint32_t)win[k][i].b;
        }
    (void)arr[44];                          /* (the CPU's writes to video memory out before the chip reads them) */

    /* The state: DTRI0's (radeon_3d_init, through r200tri.c), then the engine's by the layer's API (r200tcl.c). */
    radeon_3d_init(coff, m.pitch_bytes, 16, zoff, m.pitch_bytes, 16, W, H);
    radeon_3d_dirty = 1;
    radeon_3d_emit();
    radeon_tcl_defaults();
    radeon_tcl_on(1);
    {
        const float vp[6] = { W / 2.0f, W / 2.0f, -H / 2.0f, H / 2.0f, 0.5f, 0.5f };
        float mgl[16];
        radeon_tcl_viewport(vp);
        for (i = 0; i < 4; i++)                 /* (GL's column-major order: radeon_tcl_matrix takes GL's) */
            for (j = 0; j < 4; j++)
                mgl[j * 4 + i] = (float)M[i][j];
        radeon_tcl_matrix(0, mgl);              /* (slot 0, MODEL_PROJ: the R200's MVP) */
        radeon_tcl_guard_band();
    }
    if (alt > 0) {
        int r;
        radeon_vertex wv[3];
        for (i = 0; i < 3; i++) {
            memset(&wv[i], 0, sizeof wv[i]);
            wv[i].x = (float)tris[1][i].x, wv[i].y = (float)tris[1][i].y, wv[i].z = (float)tris[1][i].z;
            wv[i].rhw = 1.0f;
            wv[i].argb = 0xFF000000u | (uint32_t)win[1][i].r << 16 | (uint32_t)win[1][i].g << 8 | (uint32_t)win[1][i].b;
        }
        radeon_3d_format(RADEON_VTX_RHW | RADEON_VTX_ARGB);
        for (r = 0; r < alt; r++) {
            radeon_tcl_on(1);
            radeon_tcl_draw(RADEON_PRIM_TRI_LIST, RADEON_CP_VC_FRMT_Z | RADEON_CP_VC_FRMT_W0 |
                            RADEON_CP_VC_FRMT_PKCOLOR, vbase, 5, 3);
            radeon_tri(&wv[0], &wv[1], &wv[2]);
            radeon_tcl_on(1);
            radeon_tcl_draw(RADEON_PRIM_TRI_LIST, RADEON_CP_VC_FRMT_Z | RADEON_CP_VC_FRMT_W0 |
                            RADEON_CP_VC_FRMT_PKCOLOR, vbase + 6u * 5u * 4u, 5, 3);
        }
    } else if (idx < 0)
        radeon_tcl_draw(RADEON_PRIM_TRI_LIST, RADEON_CP_VC_FRMT_Z | RADEON_CP_VC_FRMT_W0 | RADEON_CP_VC_FRMT_PKCOLOR,
                        vbase, 5, 9);
    else {
        static const uint16_t ix[9] = { 0, 1, 2, 3, 4, 5, 6, 7, 8 };
        r200_tcl_index_mode = idx;
        r200_tcl_index_mem = aoff + 8192u, r200_tcl_index_bytes = 4096u;
        if (ixs && va_kb >= 64) {               /* (the index ring in the system-memory area, 32 KB in) */
            r200_tcl_index_sys = radeon_cp_varea + 32768u, r200_tcl_index_sys_chip = radeon_cp_varea_gart + 32768u;
            hx_log("DTCL2-IXS index ring at chip address %08lx", (unsigned long)r200_tcl_index_sys_chip);
        }
        radeon_tcl_draw_indexed(RADEON_PRIM_TRI_LIST, RADEON_CP_VC_FRMT_Z | RADEON_CP_VC_FRMT_W0 |
                                RADEON_CP_VC_FRMT_PKCOLOR, vbase, 5, ix, 9);
    }
    radeon_cp_flush();
    if (radeon_sync(2000000) != 0)
        hx_log("DTCL2 the engine did not go idle (rbbm_status=%08lx)", (unsigned long)radeon_rd(0x0E40));
    hx_log("DTCL2-STAT rot=%g %s%d alt=%d rbbm_status=%08lx", rot, idx < 0 ? "vbuf" : "idx=", idx < 0 ? 0 : idx, alt,
           (unsigned long)radeon_rd(0x0E40));
    for (k = 0; k < 3; k++)
        hx_log("DTCL2-REF triangle %d: (%.3f, %.3f, %.4f) (%.3f, %.3f, %.4f) (%.3f, %.3f, %.4f)", k, tris[k][0].x,
               tris[k][0].y, tris[k][0].z, tris[k][1].x, tris[k][1].y, tris[k][1].z, tris[k][2].x, tris[k][2].y,
               tris[k][2].z);

    who = malloc(W * H);
    zref = malloc(W * H * 2);
    if (!who || !zref)
        hx_done(1);
    memset(hist, 0, sizeof hist);
    for (k = 0; k < 2; k++) {
        int miss = 0;
        reference(k ? 0.0 : 0.5);
        for (y = 0; y < H; y++)
            for (x = 0; x < W; x++) {
                uint16_t p = *(volatile uint16_t *)(radeon.fb + coff + (uint32_t)y * m.pitch_bytes + (uint32_t)x * 2);
                miss += (p != 0) != (who[y * W + x] >= 0);
            }
        if (k) cov_whole = miss; else cov_half = miss;
    }
    reference(cov_whole < cov_half ? 0.0 : 0.5);
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++) {
            uint16_t p = *(volatile uint16_t *)(radeon.fb + coff + (uint32_t)y * m.pitch_bytes + (uint32_t)x * 2);
            int w = who[y * W + x], r, g, b, e, er, eg, eb;
            double l[3], off = cov_whole < cov_half ? 0.0 : 0.5;
            if (w < 0 || p == 0)
                continue;
            drawn++;
            r = ((p >> 11) & 31) * 255 / 31, g = ((p >> 5) & 63) * 255 / 63, b = (p & 31) * 255 / 31;
            inside(tris[w], x + off, y + off, l);
            er = abs(r - (int)(l[0] * tris[w][0].r + l[1] * tris[w][1].r + l[2] * tris[w][2].r));
            eg = abs(g - (int)(l[0] * tris[w][0].g + l[1] * tris[w][1].g + l[2] * tris[w][2].g));
            eb = abs(b - (int)(l[0] * tris[w][0].b + l[1] * tris[w][1].b + l[2] * tris[w][2].b));
            e = er > eg ? er : eg;
            e = eb > e ? eb : e;
            hist[e > 255 ? 255 : e]++;
            if (e > 40)
                wrong_winner++;
            else if (e > worst) {
                worst = e;
                sprintf(where, "at %d,%d (triangle %d): %04x", x, y, w, p);
            }
        }
    if (nocheck)
        hx_log("DTCL2 nocheck: %d drawn, coverage misses %d/%d, worst %d %s", drawn, cov_half, cov_whole, worst, where);
    else {
        int miss = cov_whole < cov_half ? cov_whole : cov_half;
        hx_test("coverage", miss <= 3 * 64, "%d pixels differ from the reference's coverage (centres %s), %d drawn",
                miss, cov_whole < cov_half ? "whole" : "half", drawn);
        hx_test("colour", drawn > 1000 && worst <= 24 && wrong_winner <= drawn / 200, "worst %d %s; %d beyond 40 "
                "(another triangle's colour: depth or order)", worst, where, wrong_winner);
    }
    if (perf > 0) {
        /* (the grid: 63 x 63 cells of 4 pixels, two triangles each, as a list: 23,814 vertices of 5 dwords) */
        static const int corner[6][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 0 }, { 1, 1 }, { 0, 1 } };
        uint32_t goff = aoff + 65536u, t0, us, n = 0;
        volatile uint32_t *g = (volatile uint32_t *)(radeon.fb + goff);
        static uint16_t ix[300];
        int r, cx, cy, c;
        for (cy = 0; cy < 63; cy++)
            for (cx = 0; cx < 63; cx++)
                for (c = 0; c < 6; c++) {
                    volatile uint32_t *v = g + n * 5;
                    v[0] = fb((float)(192 + (cx + corner[c][0]) * 4.0)), v[1] = fb((float)(112 + (cy + corner[c][1]) * 4.0));
                    v[2] = fb(0.1f), v[3] = fb(1.0f);
                    v[4] = 0xFF000000u | (uint32_t)(cx * 4) << 16 | (uint32_t)(cy * 4) << 8 | 0x80u;
                    n++;
                }
        (void)g[n * 5 - 1];
        radeon_sync(1000000);
        t0 = sys_time_us();
        for (r = 0; r < perf; r++)
            radeon_tcl_draw(RADEON_PRIM_TRI_LIST, RADEON_CP_VC_FRMT_Z | RADEON_CP_VC_FRMT_W0 |
                            RADEON_CP_VC_FRMT_PKCOLOR, radeon.fb_location + goff, 5, (int)n);
        radeon_cp_flush();
        radeon_sync(10000000);
        us = sys_time_us() - t0;
        hx_log("DTCL2-PERF %d draws of %lu vertices in %lu us: %lu vertices a second", perf, (unsigned long)n,
               (unsigned long)us, us ? (unsigned long)((double)perf * n * 1e6 / us) : 0ul);
        /* (small draws: 100 indexed draws of 300 indices from the grid, each after a matrix of its own) */
        for (i = 0; i < 300; i++)
            ix[i] = (uint16_t)i;
        r200_tcl_index_mode = 0;
        r200_tcl_index_mem = aoff + 8192u, r200_tcl_index_bytes = 49152u;
        {   /* (the same draws without a matrix between: what a matrix's load and its SE_TCL_STATE_FLUSH cost) */
            uint32_t tc;
            t0 = sys_time_us();
            for (r = 0; r < perf * 100; r++)
                radeon_tcl_draw_indexed(RADEON_PRIM_TRI_LIST, RADEON_CP_VC_FRMT_Z | RADEON_CP_VC_FRMT_W0 |
                                        RADEON_CP_VC_FRMT_PKCOLOR, radeon.fb_location + goff +
                                        (uint32_t)(r % 70) * 300u * 20u, 5, ix, 300);
            tc = sys_time_us() - t0;
            radeon_cp_flush();
            radeon_sync(10000000);
            us = sys_time_us() - t0;
            hx_log("DTCL2-DRAWS0 %d draws of 300 indices, no matrix between: %lu us (the CPU's loop %lu us): %lu us each",
                   perf * 100, (unsigned long)us, (unsigned long)tc, (unsigned long)(us / (unsigned long)(perf * 100)));
        }
        t0 = sys_time_us();
        for (r = 0; r < perf * 100; r++) {
            float mgl[16];
            for (i = 0; i < 4; i++)
                for (j = 0; j < 4; j++)
                    mgl[j * 4 + i] = (float)M[i][j] + (i == 0 && j == 3 ? (float)(r % 7) * 0.001f : 0.0f);
            radeon_tcl_matrix(0, mgl);
            radeon_tcl_draw_indexed(RADEON_PRIM_TRI_LIST, RADEON_CP_VC_FRMT_Z | RADEON_CP_VC_FRMT_W0 |
                                    RADEON_CP_VC_FRMT_PKCOLOR, radeon.fb_location + goff + (uint32_t)(r % 70) * 300u * 20u,
                                    5, ix, 300);
        }
        {
            const uint32_t tc = sys_time_us() - t0;
            hx_log("DTCL2-DRAWS the CPU's loop %lu us", (unsigned long)tc);
        }
        radeon_cp_flush();
        radeon_sync(10000000);
        us = sys_time_us() - t0;
        hx_log("DTCL2-DRAWS %d draws of 300 indices, a matrix each, in %lu us: %lu draws a second (%lu us each)",
               perf * 100, (unsigned long)us, us ? (unsigned long)((double)perf * 100 * 1e6 / us) : 0ul,
               (unsigned long)(us / (unsigned long)(perf * 100)));
    }
    radeon_cp_stop();
    radeon_text_mode();
    radeon_unmap();
    hx_done(hx_failures() ? 1 : 0);
    return 0;
}
