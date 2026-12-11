/* pm2tri0.c - PM2TRI0: the Permedia 2's first triangles by register writes (docs/permedia2.md, PM2; SISTRI0's and
 * STRI0's way). In 640x480x16 (the layer's own mode), the localbuffer at 1 MB, through the Delta's float vertex
 * stores, each step named before it runs (<NAME>-STEP), every wait bounded, the engine's registers said if it
 * stops (and then nothing more is sent):
 *
 *   gouraud    one Gouraud triangle (red, green, blue corners at sixteenths of a pixel), no Z: coverage against
 *              sample points at pixel centres (x + 0.5, OpenGL's) and at whole pixels, the wrong pixels by edge
 *              (extra or missing on the left, right, top, bottom: the raster rule); the colours against the plane
 *   delta      the registers the Delta loaded for it, read back after a Sync (StartXDom, dXDom, StartY, Count, the
 *              colour DDA, ZStart...), beside the host's own set-up (TI appendix D): does the Delta's match
 *   depth      three overlapping triangles at z 0.5, 0.25 and 0.75 (LESS, written; Z16 cleared to FFFF by the CPU):
 *              which won each pixel, and the Z16 each z wrote (z x 65535 or 65536?)
 *   zrange     squares at z from 0 to 1 (ALWAYS, written): the Z16 for each, whether 0.5 + 1/65536 is told apart
 *              from 0.5 (16 bits) and what 1.0 writes
 *   z15        the same with the localbuffer as Z15 + S1 (LBReadFormat/LBWriteFormat 15 and 1, DeltaMode's 15-bit
 *              depth): the Z15 each z wrote, the stencil bit left alone
 *   stencil    Z15 + S1: a triangle writing the stencil (ALWAYS, REPLACE 1), then a larger one drawn where it EQUALs
 *              1: only inside the first; the bit read back
 *   cull       a clockwise and a counter-clockwise triangle (on the screen, y down) with the Delta's culling: which
 *              one "negative area" rejects
 *   clear3d    pm2_3d_clear: block fills of the screen and the localbuffer under the 3D state, read back
 *   uvscale    what s and t are in (pm23d.h): texels per unit of s on a 256 and a 64 map; the layer set from it
 *   texture    one triangle textured COPY NEAREST from a 64 x 64 RGB565 map at about 0.6 texels a pixel, then LINEAR:
 *              the texels against OpenGL's sampling with the fitted offset
 *   gouraud-32 (with 32) the Gouraud triangle in 640x480x32: 8-bit colours or 5551's (TI contradicts itself)
 *
 *   PM2TRI0 [xyb=F] [packed] [flatconst] [nosub] [persp=0|1] [param=0|1|2] [st=maps|texels,MUL] [32] [only=STEP]
 *
 *   xyb       pm2_3d_xy_bias (0): added to every x and y the layer sends
 *   packed    the colour as one packed word (vertex slot 14) instead of four floats
 *   nosub     the sub-pixel correction off (DeltaMode and the draw command)
 *   persp     TextureAddressMode's perspective always (1, the default) or only when q differ (0)
 *   param     DeltaMode's TextureParameterMode: 0 as given, 1 clamped, 2 normalised (the default)
 *   st        skip uvscale's setting: s = u x MUL (maps) or u x 2^lw x MUL (texels)
 *
 * Writes: the layer's mode set and restore (pm2.h), its 3D registers through the FIFO; the CPU writes the screen,
 * the localbuffer (1 MB), the textures (2 MB..) and the 32-bit strips (3 MB) and reads them back. Lines on COM1 and
 * in <out>\PM2TRI0.TXT; HX-TEST lines: map, mode-16, gouraud, delta, depth, zrange, z15, stencil, cull, clear3d,
 * uvscale, texture, texture-linear, (mode-32, gouraud-32), engine-idle, restore. */
#include "pm23d.h"

static const char *only;
static int want(const char *s) { return !only || !strcmp(only, s); }

typedef struct { float x, y, z; uint32_t argb; } V;
static const V tris[3][3] = {
    { { 100.1875f, 100.3125f, 0.5f, 0xFFFF0000u }, { 500.4375f, 120.0625f, 0.5f, 0xFF00FF00u },
      { 300.5625f, 400.6875f, 0.5f, 0xFF0000FFu } },
    { { 200.3125f, 150.1875f, 0.25f, 0xFFFFFFFFu }, { 450.0625f, 160.5625f, 0.25f, 0xFFFFFFFFu },
      { 320.6875f, 350.4375f, 0.25f, 0xFFFFFFFFu } },
    { { 150.5625f, 300.0625f, 0.75f, 0xFFFFFF00u }, { 250.1875f, 50.4375f, 0.75f, 0xFFFFFF00u },
      { 400.3125f, 380.5625f, 0.75f, 0xFFFFFF00u } },
};

static void tri_of(const V *t, pm2_vertex *v)
{
    int i;
    for (i = 0; i < 3; i++)
        v[i] = p3_v(t[i].x, t[i].y, t[i].z, t[i].argb);
}

static uint16_t lb_at(int x, int y) { return *(volatile uint16_t *)(pm2.fb + P3_ZOFF + (uint32_t)(y * W + x) * 2u); }
static uint16_t px_at(int x, int y) { return *(volatile uint16_t *)(pm2.fb + (uint32_t)(y * W + x) * 2u); }

/* The wrong pixels of one triangle by its nearest edge: extra (drawn, the reference not) or missing, on its left,
   right, top or bottom (the edge's outward normal) */
static void edge_report(const char *name, const pm2_vertex *v)
{
    long n[2][4] = { { 0 } };
    int x, y, i;
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++) {
            const int card = px_at(x, y) != 0, ref = pr_mask[y * W + x] != 0;
            double best = 1e9, nx = 0, ny = 0;
            if (card == ref || pr_mask[y * W + x] == 2)
                continue;
            for (i = 0; i < 3; i++) {       /* (the nearest edge's outward normal) */
                const pm2_vertex *p = &v[i], *q = &v[(i + 1) % 3], *o = &v[(i + 2) % 3];
                const double ex = q->x - p->x, ey = q->y - p->y, len = sqrt(ex * ex + ey * ey);
                double ox = ey / len, oy = -ex / len, d;
                if ((o->x - p->x) * ox + (o->y - p->y) * oy > 0)
                    ox = -ox, oy = -oy;
                d = fabs((x + 0.5 - p->x) * ox + (y + 0.5 - p->y) * oy);
                if (d < best)
                    best = d, nx = ox, ny = oy;
            }
            n[card][fabs(nx) >= fabs(ny) ? (nx < 0 ? 0 : 1) : (ny < 0 ? 2 : 3)]++;
        }
    say("PM2TRI0-EDGES %s extra (drawn, OpenGL's not): left %ld right %ld top %ld bottom %ld; missing: left %ld right "
        "%ld top %ld bottom %ld", name, n[1][0], n[1][1], n[1][2], n[1][3], n[0][0], n[0][1], n[0][2], n[0][3]);
}

static void gouraud_case(const char *name)
{
    pm2_vertex v[3];
    pr_vertex r[3];
    pr_result res;
    long halves, wholes;
    int i;
    say("PM2TRI0-STEP %s: the screen cleared by the CPU, one Gouraud triangle (red, green, blue corners), no Z", name);
    pr_reset();
    p3_clear(0, 0xFFFF);
    pm2_3d_depth(0, PM2_Z_ALWAYS, 0);
    tri_of(tris[0], v);
    if (pm2_tri(&v[0], &v[1], &v[2]) < 0 || !p3_synced(name))
        return;
    say("PM2TRI0-PRIM %s DeltaMode %08lx DrawTriangle %08lx, %lu words", name, (unsigned long)pm2_3d_delta_mode,
        (unsigned long)pm2_3d_draw_cmd, (unsigned long)pm2_3d_words);
    for (i = 0; i < 3; i++)
        p3_to_ref(&v[i], &r[i]);
    pr.centre = 0.5;
    pr_clear(0, 0xFFFF);
    pr_tri(&r[0], &r[1], &r[2]);
    pr_compare(pm2.fb, p3_pitch, 255, &res);
    halves = res.cover;
    edge_report("centres at x + 0.5", v);
    pr.centre = 0;
    pr_clear(0, 0xFFFF);
    pr_tri(&r[0], &r[1], &r[2]);
    pr_compare(pm2.fb, p3_pitch, 255, &res);
    wholes = res.cover;
    edge_report("centres at x", v);
    pr.centre = wholes < halves ? 0 : 0.5;
    say("PM2TRI0-CENTRE %s pixels drawn otherwise: %ld against centres at x + 0.5 (OpenGL's), %ld at x (with xyb %g)",
        name, halves, wholes, (double)pm2_3d_xy_bias);
    pr_clear(0, 0xFFFF);
    pr_tri(&r[0], &r[1], &r[2]);
    pr_compare(pm2.fb, p3_pitch, 1, &res);
    check(name, res.drawn > 1000 && res.cover < 200 && res.colour * 100 < res.drawn,
          "%ld drawn; coverage %ld off (centres at %s), colour %ld beyond a step (steps 1/2/3+: %ld/%ld/%ld)%s%s",
          res.drawn, res.cover, pr.centre ? "x + 0.5" : "x", res.colour, res.hist[1], res.hist[2], res.hist[3],
          res.first[0] ? "; first: " : "", res.first);
}

/* ---- delta: the Delta's loads read back (after a Sync each: TI 3.7), beside the host's set-up for the triangle
   (TI appendix D: the dominant edge from the top vertex to the bottom one, its slope, the colour's plane) */
static double fx(uint32_t raw) { return (double)((int32_t)(raw << 4) >> 4) / 65536.0; }     /* 12.15 at bit 16 */
static double fc(uint32_t raw) { return (double)((int32_t)(raw << 8) >> 8) / 32768.0; }     /* 9.11 at bit 15 */

static void delta_case(void)
{
    static const struct { const char *name; uint32_t reg; int kind; } regs[] = {
        { "StartXDom", PM2_START_X_DOM, 0 }, { "dXDom", PM2_DX_DOM, 0 }, { "StartXSub", PM2_START_X_SUB, 0 },
        { "dXSub", PM2_DX_SUB, 0 }, { "StartY", PM2_START_Y, 0 }, { "dY", PM2_DY, 0 }, { "Count", PM2_COUNT, 2 },
        { "RStart", PM2_RSTART, 1 }, { "dRdx", PM2_DRDX, 1 }, { "dRdyDom", PM2_DRDY_DOM, 1 },
        { "GStart", PM2_GSTART, 1 }, { "BStart", PM2_BSTART, 1 }, { "AStart", PM2_ASTART, 1 },
        { "ZStartU", PM2_ZSTART_U, 2 }, { "ZStartL", PM2_ZSTART_L, 2 }, { "dZdxU", PM2_DZDX_U, 2 },
        { "dZdyDomU", PM2_DZDY_DOM_U, 2 }, { "DeltaMode", PM2_DELTA_MODE, 2 },
    };
    const V *t = tris[0];
    const V *o[3] = { &t[0], &t[1], &t[2] }, *s;
    double area, dxdom, drdx, drdy;
    char line[300];
    unsigned i;
    int len = 0, ok = 1;
    say("PM2TRI0-STEP delta: the Gouraud triangle's set-up registers read back (a Sync before each)");
    if (o[1]->y < o[0]->y) s = o[0], o[0] = o[1], o[1] = s;
    if (o[2]->y < o[1]->y) s = o[1], o[1] = o[2], o[2] = s;
    if (o[1]->y < o[0]->y) s = o[0], o[0] = o[1], o[1] = s;
    area = (t[1].x - t[0].x) * (t[2].y - t[0].y) - (t[2].x - t[0].x) * (t[1].y - t[0].y);
    dxdom = (o[2]->x - o[0]->x) / (o[2]->y - o[0]->y);
    /* (red's plane: the corners' red 255, 0, 0) */
    drdx = -(255.0 * (t[2].y - t[1].y)) / area;
    drdy = (255.0 * (t[2].x - t[1].x)) / area;
    say("PM2TRI0-DELTA host: top (%.4f, %.4f), bottom (%.4f, %.4f): dXDom %.6f; red's plane dR/dx %.5f, dR/dy %.5f, "
        "along the dominant edge %.5f a line; red at the top %.3f", (double)o[0]->x, (double)o[0]->y, (double)o[2]->x,
        (double)o[2]->y, dxdom, drdx, drdy, drdy + drdx * dxdom, (double)((o[0]->argb >> 16) & 255));
    for (i = 0; i < sizeof regs / sizeof regs[0]; i++) {
        const uint32_t raw = pm2_gp_read(regs[i].reg);
        if (raw == 0xDEADDEADu)
            ok = 0;
        if (len > 200) {
            say("PM2TRI0-DELTA%s", line);
            len = 0;
        }
        len += snprintf(line + len, sizeof line - (size_t)len, " %s=%08lx", regs[i].name, (unsigned long)raw);
        if (regs[i].kind == 0)
            len += snprintf(line + len, sizeof line - (size_t)len, "(%.5f)", fx(raw));
        else if (regs[i].kind == 1)
            len += snprintf(line + len, sizeof line - (size_t)len, "(%.5f)", fc(raw));
    }
    if (len)
        say("PM2TRI0-DELTA%s", line);
    check("delta", ok, "%s (the values in brackets: X and Y as 12.15 at bit 16, colours as 9.11 at bit 15; the host's "
          "set-up on the line before)", ok ? "the registers read back" : "a Sync failed: not read");
}

static void depth_case(void)
{
    static const int px[3][2] = { { 300, 130 }, { 320, 200 }, { 250, 80 } };   /* (each its own triangle's winner) */
    pm2_vertex v[3];
    int k, good = 0;
    say("PM2TRI0-STEP depth: Z16 at %lx = ffff by the CPU, three triangles at z 0.5, 0.25, 0.75, LESS and written",
        (unsigned long)P3_ZOFF);
    pr_reset();
    p3_clear(0, 0xFFFF);
    pm2_3d_depth(1, PM2_Z_LESS, 1);
    pr.ztest = 1, pr.zfunc = PM2_Z_LESS, pr.zwrite = 1;
    for (k = 0; k < 3; k++) {
        tri_of(tris[k], v);
        p3_both(&v[0], &v[1], &v[2]);
    }
    pm2_3d_depth(0, PM2_Z_ALWAYS, 0);
    (void)p3_result("depth", 0.01, 1);
    for (k = 0; k < 3; k++) {
        const uint16_t zz = lb_at(px[k][0], px[k][1]);
        const double z = tris[k][0].z;
        say("PM2TRI0-Z z=%.3f at %d,%d: %04x (x 65535 = %04x, x 65536 = %04x, x 32767 = %04x)", z, px[k][0],
            px[k][1], zz, (unsigned)(z * 65535), (unsigned)(z * 65536 > 65535 ? 65535 : z * 65536),
            (unsigned)(z * 32767));
        good += abs(zz - (int)(z * 65535)) <= 2;
    }
    say("PM2TRI0-Z %d of 3 within 2 of z x 65535", good);
}

static const double zs[] = { 0, 1.0 / 65536, 1.0 / 32768, 3.0 / 65536, 0.125, 0.25, 0.5, 0.5 + 1.0 / 65536,
                             0.5 + 1.0 / 32768, 0.75, 0.999, 0.99998, 1.0 };
#define NZ ((int)(sizeof zs / sizeof zs[0]))

/* squares of 12 x 12 at each z (ALWAYS, written), each read back at its centre */
static void zrange(const char *name, int z15)
{
    char line[400];
    int k, len, fine = 0, top = 0;
    uint16_t half = 0;
    say("PM2TRI0-STEP %s: %d squares at z from 0 to 1 (ALWAYS, written), the localbuffer %s, cleared to %04x", name, NZ,
        z15 ? "Z15 + S1" : "Z16", z15 ? 0x2AAA : 0xAAAA);
    pr_reset();
    p3_clear(0, z15 ? 0x2AAA : 0xAAAA);
    pm2_3d_zbuf(P3_ZOFF, W, z15);
    pm2_3d_depth(1, PM2_Z_ALWAYS, 1);
    for (k = 0; k < NZ; k++) {
        const float x0 = (float)(20 + (k % 11) * 50), y0 = (float)(40 + (k / 11) * 50);
        pm2_vertex v[4];
        int i;
        for (i = 0; i < 4; i++)
            v[i] = p3_v(x0 + (i & 1 ? 12 : 0), y0 + (i & 2 ? 12 : 0), (float)zs[k], 0xFF808080u);
        (void)pm2_tri(&v[0], &v[1], &v[2]);
        (void)pm2_tri(&v[1], &v[3], &v[2]);
    }
    pm2_3d_depth(0, PM2_Z_ALWAYS, 0);
    pm2_3d_zbuf(P3_ZOFF, W, 0);
    if (!p3_synced(name))
        return;
    len = snprintf(line, sizeof line, "PM2TRI0-ZRANGE %s", z15 ? "z15" : "z16");
    for (k = 0; k < NZ; k++) {
        const uint16_t zz = lb_at(20 + (k % 11) * 50 + 6, 40 + (k / 11) * 50 + 6);
        len += snprintf(line + len, sizeof line - (size_t)len, " %.6g:%04x", zs[k], zz);
        if (k == 6)
            half = zz;
        if (k == 7)
            fine = zz != half;
        if (k == NZ - 1)
            top = zz;
    }
    say("%s", line);
    if (z15)
        check(name, 1, "z 0.5 wrote %04x (x 32767 = 3fff), 1.0 wrote %04x; bit 15 (the stencil, cleared 0) %s",
              half, top, (half | top) & 0x8000 ? "SET: the depth reached the stencil bit" : "left alone");
    else
        check(name, 1, "z 0.5 wrote %04x (x 65535 = 7fff, x 65536 = 8000); 0.5 + 1/65536 %s 0.5; 1.0 wrote %04x",
              half, fine ? "told apart from" : "the same as", top);
}

static void stencil_case(void)
{
    static const V a[3] = { { 200, 150, 0.5f, 0xFFFF0000u }, { 440, 170, 0.5f, 0xFFFF0000u },
                            { 300, 330, 0.5f, 0xFFFF0000u } };
    static const V b[3] = { { 120, 100, 0.5f, 0xFF00FF00u }, { 560, 110, 0.5f, 0xFF00FF00u },
                            { 330, 420, 0.5f, 0xFF00FF00u } };
    pm2_vertex v[3];
    long set_in = 0, set_out = 0;
    int x, y;
    say("PM2TRI0-STEP stencil: Z15 + S1 cleared 0; a red triangle ALWAYS / REPLACE 1, then a larger green one where "
        "the stencil EQUALs 1");
    pr_reset();
    p3_clear(0, 0);
    pm2_3d_zbuf(P3_ZOFF, W, 1);
    pr.stencil = 1, pr.zmax = 32767, pr.zscale = 32767;
    pm2_3d_stencil(1, PM2_Z_ALWAYS, 1, PM2_S_KEEP, PM2_S_KEEP, PM2_S_REPLACE);
    pr.stest = 1, pr.sfunc = PM2_Z_ALWAYS, pr.sref = 1, pr.sfail = pr.dpfail = PM2_S_KEEP, pr.dppass = PM2_S_REPLACE;
    tri_of(a, v);
    p3_both(&v[0], &v[1], &v[2]);
    pm2_3d_stencil(1, PM2_Z_EQUAL, 1, PM2_S_KEEP, PM2_S_KEEP, PM2_S_KEEP);
    pr.sfunc = PM2_Z_EQUAL, pr.dppass = PM2_S_KEEP;
    tri_of(b, v);
    p3_both(&v[0], &v[1], &v[2]);
    pm2_3d_stencil(0, PM2_Z_ALWAYS, 0, 0, 0, 0);
    pm2_3d_zbuf(P3_ZOFF, W, 0);
    if (!p3_synced("stencil"))
        return;
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++) {
            const int s = lb_at(x, y) >> 15, want = pr_lb[y * W + x] >> 15;
            if (pr_mask[y * W + x] == 2)
                continue;
            set_in += s && want, set_out += s != want;
        }
    say("PM2TRI0-STENCIL bit 15 set at %ld pixels as the reference, %ld otherwise", set_in, set_out);
    pr.zmax = 65535, pr.zscale = 65535;
    (void)p3_result("stencil", 0.01, 1);
}

static void cull_case(void)
{
    /* (clockwise on the screen, y down: top left, top right, bottom) */
    static const V cw[3] = { { 80, 100, 0.5f, 0xFFFF0000u }, { 280, 110, 0.5f, 0xFFFF0000u },
                             { 170, 300, 0.5f, 0xFFFF0000u } };
    static const V ccw[3] = { { 360, 100, 0.5f, 0xFF00FF00u }, { 450, 300, 0.5f, 0xFF00FF00u },
                              { 560, 110, 0.5f, 0xFF00FF00u } };
    int which, drawn[3][2];
    say("PM2TRI0-STEP cull: a red clockwise (on the screen) and a green counter-clockwise triangle, culling off, then "
        "rejecting negative area, then positive");
    for (which = 0; which <= 2; which++) {
        pm2_vertex v[3];
        p3_clear(0, 0xFFFF);
        pm2_3d_cull(which);
        tri_of(cw, v);
        (void)pm2_tri(&v[0], &v[1], &v[2]);
        tri_of(ccw, v);
        (void)pm2_tri(&v[0], &v[1], &v[2]);
        if (!p3_synced("cull"))
            return;
        drawn[which][0] = px_at(170, 150) != 0;
        drawn[which][1] = px_at(470, 150) != 0;
    }
    pm2_3d_cull(0);
    check("cull", drawn[0][0] && drawn[0][1] && drawn[1][0] != drawn[1][1] && drawn[2][0] != drawn[2][1]
          && drawn[1][0] == drawn[2][1], "off: %s %s; rejecting negative: %s %s; positive: %s %s (\"negative area\" "
          "is %s on the screen)", drawn[0][0] ? "cw" : "-", drawn[0][1] ? "ccw" : "-", drawn[1][0] ? "cw" : "-",
          drawn[1][1] ? "ccw" : "-", drawn[2][0] ? "cw" : "-", drawn[2][1] ? "ccw" : "-",
          !drawn[1][0] && drawn[1][1] ? "clockwise" : drawn[1][0] && !drawn[1][1] ? "counter-clockwise" : "neither");
}

static void clear3d_case(void)
{
    long bad_c = 0, bad_z = 0;
    int x, y;
    say("PM2TRI0-STEP clear3d: pm2_3d_clear(colour 1234, localbuffer 5678) by block fills under the 3D state");
    p3_clear(0, 0);
    pm2_3d_clear(1, 0x1234, 1, 0x5678);
    if (!p3_synced("clear3d"))
        return;
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++)
            bad_c += px_at(x, y) != 0x1234, bad_z += lb_at(x, y) != 0x5678;
    check("clear3d", !bad_c && !bad_z, "%ld screen pixels and %ld localbuffer words not as filled (the screen at 0,0 "
          "%04x, the localbuffer %04x)", bad_c, bad_z, px_at(0, 0), lb_at(0, 0));
}

static void texture_case(int linear)
{
    static uint16_t tex[64 * 64];
    static uint32_t tex32[64 * 64];
    const char *name = linear ? "texture-linear" : "texture";
    pm2_texture t;
    pm2_vertex v[3];
    int i, j;
    say("PM2TRI0-STEP %s: a 64 x 64 RGB565 map at %lx, one triangle COPY %s, about 0.6 texels a pixel", name,
        (unsigned long)P3_TOFF, linear ? "LINEAR" : "NEAREST");
    for (j = 0; j < 64; j++)
        for (i = 0; i < 64; i++) {
            const unsigned rr = 32 + i * 3, gg = 32 + j * 3, bb = ((i ^ j) & 8) ? 224 : 96;
            tex[j * 64 + i] = (uint16_t)((rr >> 3) << 11 | (gg >> 2) << 5 | bb >> 3);
            tex32[j * 64 + i] = 0xFF000000u | (uint32_t)((rr >> 3) << 3 | rr >> 5) << 16
                                | (uint32_t)((gg >> 2) << 2 | gg >> 6) << 8 | ((bb >> 3) << 3 | bb >> 5);
        }
    memset(&t, 0, sizeof t);
    t.base = P3_TOFF, t.fmt = PM2_TF_565, t.lw = t.lh = 6, t.linear = linear, t.env = PM2_ENV_COPY;
    t.wrap_s = t.wrap_t = PM2_WRAP_REPEAT;
    if (pm2_tex_load(&t, tex) < 0) {
        check(name, 0, "the map couldn't be written");
        return;
    }
    pr_reset();
    p3_clear(0, 0xFFFF);
    pm2_3d_texture(&t);
    pr.tex = 1, pr.env = PM2_ENV_COPY, pr.lw = pr.lh = 6, pr.linear = linear, pr.texel = tex32;
    pr.wrap_s = pr.wrap_t = PM2_WRAP_REPEAT;
    tri_of(tris[0], v);
    for (i = 0; i < 3; i++)
        v[i].u = (float)((tris[0][i].x - 100) * 0.6 / 64), v[i].v = (float)((tris[0][i].y - 100) * 0.6 / 64);
    p3_both(&v[0], &v[1], &v[2]);
    pm2_3d_texture(NULL);
    (void)p3_result(name, linear ? 0.02 : 0.03, linear ? 2 : 1);
}

static void gouraud32_case(void)
{
    pm2_vertex v[3];
    pr_vertex r[3];
    long inside = 0, near8 = 0, low_zero = 0;
    int x, y, i;
    if (p3_mode(32) < 0)
        return;
    say("PM2TRI0-STEP gouraud-32: the Gouraud triangle in 640x480x32 (TI: 'true colour accuracy' and '5551 quality' "
        "both said)");
    for (i = 0; i < W * H; i++)
        ((volatile uint32_t *)pm2.fb)[i] = 0;
    tri_of(tris[0], v);
    if (pm2_tri(&v[0], &v[1], &v[2]) < 0 || !p3_synced("gouraud-32"))
        return;
    for (i = 0; i < 3; i++)
        p3_to_ref(&v[i], &r[i]);
    pr_reset();
    pr.centre = 0.5;
    pr_clear(0, 0xFFFF);
    pr_tri(&r[0], &r[1], &r[2]);
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++) {
            const uint32_t p = ((volatile uint32_t *)pm2.fb)[y * W + x];
            double w[3];
            int k, ok = 1;
            if (pr_mask[y * W + x] != 1 || !p)
                continue;
            inside++;
            /* (the plane's 8-bit colour: the barycentric weights from the reference's 565 isn't enough; recomputed) */
            {
                const double area = (r[1].x - r[0].x) * (r[2].y - r[0].y) - (r[2].x - r[0].x) * (r[1].y - r[0].y);
                const double px = x + 0.5, py = y + 0.5;
                w[0] = ((r[1].x - px) * (r[2].y - py) - (r[2].x - px) * (r[1].y - py)) / area;
                w[1] = ((r[2].x - px) * (r[0].y - py) - (r[0].x - px) * (r[2].y - py)) / area;
                w[2] = 1 - w[0] - w[1];
            }
            for (k = 0; k < 3; k++) {
                const double want = k == 0 ? w[0] * r[0].r + w[1] * r[1].r + w[2] * r[2].r
                                  : k == 1 ? w[0] * r[0].g + w[1] * r[1].g + w[2] * r[2].g
                                           : w[0] * r[0].b + w[1] * r[1].b + w[2] * r[2].b;
                const int got = (int)((p >> (16 - 8 * k)) & 255u);
                ok &= fabs(got - want) <= 2;
            }
            near8 += ok;
            low_zero += (p & 0x070707u) == 0;
        }
    check("gouraud-32", inside > 1000, "%ld pixels inside: %ld within 2 of the plane in all 8 bits, %ld with the low "
          "three bits of every channel 0 (%s)", inside, near8, low_zero, low_zero * 2 > inside ?
          "5-bit quality: TI's '5551' sentence holds" : near8 * 10 > inside * 9 ? "true colour" : "neither: see the "
          "file's pixels");
}

int main(int argc, char **argv)
{
    int i, d32 = 0, st_given = 0;
    for (i = 1; i < argc; i++) {
        if (!strncmp(argv[i], "xyb=", 4)) pm2_3d_xy_bias = (float)atof(argv[i] + 4);
        else if (!strcmp(argv[i], "packed")) pm2_3d_packed = 1;
        else if (!strcmp(argv[i], "flatconst")) pm2_3d_flat_const = 1;
        else if (!strcmp(argv[i], "nosub")) pm2_3d_subpixel = 0;
        else if (!strncmp(argv[i], "persp=", 6)) pm2_3d_persp = atoi(argv[i] + 6);
        else if (!strncmp(argv[i], "param=", 6)) pm2_3d_tex_param = atoi(argv[i] + 6);
        else if (!strncmp(argv[i], "st=", 3)) {
            pm2_3d_st_texels = !strncmp(argv[i] + 3, "texels", 6);
            pm2_3d_st_mul = strchr(argv[i], ',') ? (float)atof(strchr(argv[i], ',') + 1) : 1.0f;
            st_given = 1;
        } else if (!strcmp(argv[i], "32")) d32 = 1;
        else if (!strncmp(argv[i], "only=", 5)) only = argv[i] + 5;
    }
    hx_init(1, argv, "pm2tri0");                /* (its own arguments only) */
    if (pm2u_start("PM2TRI0") < 0)
        finish(1);
    say("PM2TRI0-ARGS xyb=%g packed=%d flatconst=%d subpixel=%d persp=%d param=%d st=%s,%g%s", (double)pm2_3d_xy_bias,
        pm2_3d_packed, pm2_3d_flat_const, pm2_3d_subpixel, pm2_3d_persp, pm2_3d_tex_param,
        pm2_3d_st_texels ? "texels" : "maps", (double)pm2_3d_st_mul, st_given ? " (given)" : " (uvscale sets it)");
    if (pr_init(W, H) < 0) {
        check("memory", 0, "no room for the reference");
        pm2_unmap();
        finish(1);
    }
    if (p3_mode(16) < 0) {
        pm2u_end(1);
        finish(1);
    }
    if (want("gouraud"))
        gouraud_case("gouraud");
    if (!pm2_dead && want("delta"))
        delta_case();
    if (!pm2_dead && want("depth"))
        depth_case();
    if (!pm2_dead && want("zrange"))
        zrange("zrange", 0);
    if (!pm2_dead && want("z15"))
        zrange("z15", 1);
    if (!pm2_dead && want("stencil"))
        stencil_case();
    if (!pm2_dead && want("cull"))
        cull_case();
    if (!pm2_dead && want("clear3d"))
        clear3d_case();
    if (!pm2_dead && !st_given && (want("uvscale") || want("texture")) && p3_uvscale()) {
        if (p3_fit_c2 == (pr.centre != 0))     /* (the texels sampled where the coverage is: the offset is the floor's) */
            pr.near_off = 0.5 * p3_fit_o2;
        else
            say("PM2TRI0-UV the texels are sampled at %s, the coverage at %s: the reference keeps near_off 0",
                p3_fit_c2 ? "x + 0.5" : "x", pr.centre ? "x + 0.5" : "x");
    }
    if (!pm2_dead && want("texture")) {
        texture_case(0);
        if (!pm2_dead)
            texture_case(1);
    }
    if (!pm2_dead && d32)
        gouraud32_case();
    say("PM2TRI0-COUNT %lu triangles, %lu words through the FIFO", (unsigned long)pm2_3d_triangles,
        (unsigned long)pm2_3d_words);
    pm2_3d_end();
    pm2u_end(1);
    finish(0);
    return 0;
}
