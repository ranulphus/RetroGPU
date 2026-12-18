/* t87: two texture maps of different sizes, as Fifth Wheel's ground at HIGH and ULTRA draws them (2026-12-18):
 *   unit 0  its world atlas, 512x512 (or a 128x128 base), RGBA grey, every level, GL_LINEAR_MIPMAP_LINEAR,
 *           GL_CLAMP, GL_SHORT texel coordinates under a texture matrix of 1/size, GL_MODULATE with the vertex
 *           colours;
 *   unit 1  a 256x256 GL_RGB grain (nine levels, the smaller ones flattened towards grey 128),
 *           GL_LINEAR_MIPMAP_LINEAR, GL_REPEAT, coordinates by glTexGen GL_OBJECT_LINEAR from the object's x, y and z
 *           (no array), GL_COMBINE MODULATE(TEXTURE, PREVIOUS) with GL_RGB_SCALE 2;
 *   GL_SHORT chunk-local vertices with unsigned-byte colours, one glDrawElements a chunk under its own translate
 *   and scale (1/32: a unit is 3.125 cm), depth tested.
 * A second map smaller than the first sampled at the first's size (GLOS Bench's farmland, 2026-12-10, in 86Box: its
 * WARP model's map-1 sizes before local patch 0141) shows here as a grain at half its scale with garbage past it; one
 * larger at the first's (128 under 256) as a quarter of the grain repeated.
 * Frames t87_0 to t87_4 look straight down on 3x3 chunks of hilly ground (an orthographic view, 4 units a pixel,
 * both maps magnified: their levels 0, whichever level a chip would choose), the top row of chunks partly above the
 * window. Each chunk's triangles start with one above the window's top edge (drawn by the engine's clip, no row) and
 * a sliver between two rows' centres (no row), the grid's first half, another sliver, the second half and another
 * triangle above the top: the triangles after them must sample map 1 at its own size.
 *   0  the 512 atlas, no fog
 *   1  the same with linear fog (on the G400 family each triangle is cut into slices of equal distance by the CPU,
 *      the slices drawn by the WARP: the slivers' slices too)
 *   2  the 128 base, no fog
 *   3  the 128 base with fog
 *   4  fog, each chunk with the 512 atlas or the 128 base, and the 256 grain or a 64x64 one (the sizes changing from
 *      draw to draw: either map's alone, or both)
 * There the texgen planes are Fifth Wheel's divided by 8 (a grain over 512 pixels, magnified twice).
 * Frames t87_5 and t87_6: Fifth Wheel's own chunk in perspective (t50's: fw_chunk.h, its modelview and projection,
 * back faces culled), the 512 atlas with coordinates made from the positions and the grain by Fifth Wheel's planes
 * exactly, S (1/256, 0.6/256, 0, 0) and T (0, 0.6/256, 1/256, 0): an 8 m repeat, minified as in the game; 6 with fog.
 * Run as it is (the WARP on the G400 family) and with SET DGL_WARP=0 (the CPU's trapezoid setup, as in a GLOS window).
 * Under DOS-GL the unit-1 environment's GL_DGL_TEXTURE_ENV_EXACT is asked, as Fifth Wheel does: logged, 1 required
 * of the G400 family, and a 0 elsewhere leaves the frames out (CT-SKIP-FRAME: the game draws no grain then). With one
 * texture unit (the G200) there is no second map: the test skips itself. */
#include "ct_mtex.h"
#include "fw_chunk.h"
#include <math.h>
#include <string.h>

#ifndef GL_COMBINE_ARB
#define GL_COMBINE_ARB        0x8570
#define GL_COMBINE_RGB_ARB    0x8571
#define GL_COMBINE_ALPHA_ARB  0x8572
#define GL_RGB_SCALE_ARB      0x8573
#define GL_PREVIOUS_ARB       0x8578
#define GL_SOURCE0_RGB_ARB    0x8580
#define GL_SOURCE1_RGB_ARB    0x8581
#define GL_OPERAND0_RGB_ARB   0x8590
#define GL_OPERAND1_RGB_ARB   0x8591
#endif
#ifndef GL_DGL_TEXTURE_ENV_EXACT
#define GL_DGL_TEXTURE_ENV_EXACT 0x1DD00
#endif

static GLuint atlas512, base128, grain256, grain64;
static int exact = -1;                  /* unit 1's GL_DGL_TEXTURE_ENV_EXACT (-1: not asked, Mesa) */

/* ---- Textures ---------------------------------------------------------------------------------------------------- */
static unsigned char lv[2][512 * 512 * 4], up[512 * 512 * 4];

/* Level 0 in lv[0] (w x w, n bytes a texel), then every level, each box-filtered from the one above; a grain's
 * (flat) uploaded flattened towards grey 128 by level / 8, as Fifth Wheel's. */
static void levels(int w, int n, GLenum fmt, int flat)
{
    int l = 0, cur = 0;
    for (;;) {
        const unsigned char *src = lv[cur];
        int i;
        if (flat && l) {
            for (i = 0; i < w * w * n; i++)
                up[i] = (unsigned char)(src[i] + (128 - src[i]) * (l > 8 ? 8 : l) / 8);
            src = up;
        }
        glTexImage2D(GL_TEXTURE_2D, l, fmt == GL_RGB ? GL_RGB : GL_RGBA, w, w, 0, fmt, GL_UNSIGNED_BYTE, src);
        if (w == 1)
            break;
        {
            const int h = w / 2;
            int x, y, c;
            for (y = 0; y < h; y++)
                for (x = 0; x < h; x++)
                    for (c = 0; c < n; c++) {
                        const unsigned char *s = lv[cur] + ((2 * y) * w + 2 * x) * n + c;
                        lv[!cur][(y * h + x) * n + c] =
                            (unsigned char)((s[0] + s[n] + s[w * n] + s[w * n + n] + 2) / 4);
                    }
        }
        cur = !cur;
        w /= 2;
        l++;
    }
}

static GLuint new_texture(GLenum wrap)
{
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, (GLint)wrap);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, (GLint)wrap);
    return t;
}

/* The atlas (or the base): grey, tiles of 128 texels, each a level of its own, a ramp and a checker of 8 texels. */
static GLuint atlas(int w)
{
    GLuint t = new_texture(GL_CLAMP);
    int x, y;
    for (y = 0; y < w; y++)
        for (x = 0; x < w; x++) {
            unsigned char *p = lv[0] + (y * w + x) * 4;
            const int tile = (x / 128 + 2 * (y / 128)) % 4;
            const int l = 40 + 20 * tile + ((x * 3 + y * 2) & 31) * 2 + ((((x >> 3) ^ (y >> 3)) & 1) ? 80 : 0);
            p[0] = p[1] = p[2] = (unsigned char)l;
            p[3] = 255;
        }
    levels(w, 4, GL_RGBA, 0);
    return t;
}

/* The grain: coloured about grey 128 (its x2 makes 128 the identity), every texel's place showing. */
static GLuint grain(int w)
{
    GLuint t = new_texture(GL_REPEAT);
    int x, y;
    for (y = 0; y < w; y++)
        for (x = 0; x < w; x++) {
            unsigned char *p = lv[0] + (y * w + x) * 3;
            const int cell = ((x >> 4) + (y >> 4)) & 1;
            p[0] = (unsigned char)(128 + ((x * 5 + y * 3) & 63) - 32 + (cell ? 30 : -30));
            p[1] = (unsigned char)(128 + ((x * 2 + y * 7) & 63) - 32 + (cell ? -20 : 20));
            p[2] = (unsigned char)(128 + ((x + y) & 31) * 2 - 31 + (((x >> 5) & 1) ? 25 : -25));
        }
    levels(w, 3, GL_RGB, 1);
    return t;
}

/* ---- The units --------------------------------------------------------------------------------------------------- */
/* Unit 0: base (size w) modulating the vertex colours, its coordinates in texels; unit 1: grain by texgen with the
 * planes divided by div, COMBINE MODULATE(TEXTURE, PREVIOUS) x2. Unit 1's answer asked under DOS-GL. */
static void units(GLuint base, int w, GLuint gr, float div)
{
    const GLfloat sp[4] = { 1.0f / 256 / div, 0.6f / 256 / div, 0, 0 };
    const GLfloat tp[4] = { 0, 0.6f / 256 / div, 1.0f / 256 / div, 0 };
    glActiveTextureARB(GL_TEXTURE0_ARB);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, base);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    glScalef(1.0f / (float)w, 1.0f / (float)w, 1);
    glActiveTextureARB(GL_TEXTURE1_ARB);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, gr);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_COMBINE_ARB);
    glTexEnvi(GL_TEXTURE_ENV, GL_COMBINE_RGB_ARB, GL_MODULATE);
    glTexEnvi(GL_TEXTURE_ENV, GL_SOURCE0_RGB_ARB, GL_TEXTURE);
    glTexEnvi(GL_TEXTURE_ENV, GL_OPERAND0_RGB_ARB, GL_SRC_COLOR);
    glTexEnvi(GL_TEXTURE_ENV, GL_SOURCE1_RGB_ARB, GL_PREVIOUS_ARB);
    glTexEnvi(GL_TEXTURE_ENV, GL_OPERAND1_RGB_ARB, GL_SRC_COLOR);
    glTexEnvf(GL_TEXTURE_ENV, GL_RGB_SCALE_ARB, 2.0f);
    glTexGeni(GL_S, GL_TEXTURE_GEN_MODE, GL_OBJECT_LINEAR);
    glTexGeni(GL_T, GL_TEXTURE_GEN_MODE, GL_OBJECT_LINEAR);
    glTexGenfv(GL_S, GL_OBJECT_PLANE, sp);
    glTexGenfv(GL_T, GL_OBJECT_PLANE, tp);
    glEnable(GL_TEXTURE_GEN_S);
    glEnable(GL_TEXTURE_GEN_T);
    if (exact < 0 && ct_has("GL_DGL_texture_env_exact")) {
        GLint v = 7;
        glGetTexEnviv(GL_TEXTURE_ENV, GL_DGL_TEXTURE_ENV_EXACT, &v);
        exact = v == 1;
        ct_log("unit 1 COMBINE MODULATE(TEXTURE, PREVIOUS) x2: GL_DGL_TEXTURE_ENV_EXACT %d", (int)v);
    }
    glMatrixMode(GL_MODELVIEW);
    glActiveTextureARB(GL_TEXTURE0_ARB);
}

static void units_off(void)
{
    glActiveTextureARB(GL_TEXTURE1_ARB);
    glDisable(GL_TEXTURE_GEN_S);
    glDisable(GL_TEXTURE_GEN_T);
    glDisable(GL_TEXTURE_2D);
    glActiveTextureARB(GL_TEXTURE0_ARB);
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glDisable(GL_TEXTURE_2D);
}

/* ---- Vertices ---------------------------------------------------------------------------------------------------- */
/* Fifth Wheel's kind: short position, short texel coordinates, unsigned-byte colour. */
typedef struct { GLshort x, y, z, pad, s, t; GLubyte c[4]; } gvtx;

static void arrays(const gvtx *v)
{
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(3, GL_SHORT, sizeof *v, &v->x);
    glEnableClientState(GL_COLOR_ARRAY);
    glColorPointer(4, GL_UNSIGNED_BYTE, sizeof *v, v->c);
    glClientActiveTextureARB(GL_TEXTURE0_ARB);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glTexCoordPointer(2, GL_SHORT, sizeof *v, &v->s);
}

static void arrays_off(void)
{
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
}

/* ---- The orthographic frames ------------------------------------------------------------------------------------- */
#define G 9                             /* a chunk's grid: G x G vertices 128 units apart (1024 units, 32 m, 256 px) */
#define CH_V (G * G + 12)
#define CH_I ((G - 1) * (G - 1) * 6 + 12)
#define DIST 100.0f                     /* the eye above the ground's zero, m */

static gvtx cv[CH_V];
static GLushort ci[CH_I];

/* Hills (units), from the world's position in units, so that chunks meet. */
static GLshort height(int xw, int zw)
{
    const double h = 320.0 + 200.0 * sin(xw * 0.004) * cos(zw * 0.0031) + 90.0 * sin((xw + zw) * 0.009);
    return (GLshort)floor(h + 0.5);
}

static void put(gvtx *v, int x, int y, int z, int s, int t, int xw, int zw)
{
    v->x = (GLshort)x, v->y = (GLshort)y, v->z = (GLshort)z, v->pad = 0, v->s = (GLshort)s, v->t = (GLshort)t;
    v->c[0] = (GLubyte)(170 + ((xw / 128) * 37 + (zw / 128) * 11) % 60);
    v->c[1] = (GLubyte)(160 + ((xw / 128) * 13 + (zw / 128) * 53) % 70);
    v->c[2] = (GLubyte)(150 + ((xw / 128) * 29 + (zw / 128) * 29) % 80);
    v->c[3] = 255;
}

static GLushort *quads(GLushort *p, int j0, int j1)
{
    int i, j;
    for (j = j0; j < j1; j++)
        for (i = 0; i < G - 1; i++) {
            const GLushort a = (GLushort)(j * G + i), b = (GLushort)(a + 1), c = (GLushort)(a + G + 1),
                           d = (GLushort)(a + G);
            *p++ = a, *p++ = b, *p++ = c;
            *p++ = a, *p++ = c, *p++ = d;
        }
    return p;
}

/* Chunk (col, row) at (x0, z0) m with a base of w texels: the grid, then four triangles that draw no row. In the
 * window (GL's rows, from the bottom) local z is at row yc - z / 4, yc = 480 - 8 z0: a triangle above the top edge
 * has every z below 4 (yc - 480); a sliver at z = 4d - 3 and 4d - 5 lies on rows yc - d + 0.75 to yc - d + 1.25,
 * where no row's centre is. Their heights differ (fog changes across them: on the G400 family they are cut into
 * slices too). Returns the number of indices. */
static int chunk(int col, int row, int x0, int z0, int w)
{
    const int yc = 480 - 8 * z0, za = 4 * (yc - 480), d1 = yc > 200 ? 100 : 12, d2 = yc > 200 ? 160 : 25;
    const int ts = w == 512 ? (col % 4) * 128 : 0, tt = w == 512 ? (row % 4) * 128 : 0;
    int i, j, n = G * G;
    GLushort *p = ci;
    for (j = 0; j < G; j++)
        for (i = 0; i < G; i++) {
            const int xw = 32 * x0 + 128 * i, zw = 32 * z0 + 128 * j;
            put(&cv[j * G + i], 128 * i, height(xw, zw), 128 * j, ts + 4 + 15 * i, tt + 4 + 15 * j, xw, zw);
        }
    /* above the top edge (rows 510 to 530), twice */
    put(&cv[n + 0], 100, 200, za - 160, ts + 10, tt + 10, 0, 0);
    put(&cv[n + 1], 700, 500, za - 120, ts + 90, tt + 20, 128, 0);
    put(&cv[n + 2], 400, 350, za - 200, ts + 50, tt + 90, 0, 128);
    put(&cv[n + 3], 300, 600, za - 140, ts + 20, tt + 30, 256, 0);
    put(&cv[n + 4], 1000, 100, za - 190, ts + 110, tt + 40, 0, 256);
    put(&cv[n + 5], 650, 400, za - 100, ts + 70, tt + 100, 256, 256);
    /* the slivers */
    put(&cv[n + 6], 100, 100, 4 * d1 - 3, ts + 10, tt + 60, 0, 0);
    put(&cv[n + 7], 900, 640, 4 * d1 - 3, ts + 110, tt + 62, 384, 0);
    put(&cv[n + 8], 500, 360, 4 * d1 - 5, ts + 60, tt + 64, 0, 384);
    put(&cv[n + 9], 40, 620, 4 * d2 - 5, ts + 12, tt + 70, 384, 384);
    put(&cv[n + 10], 980, 80, 4 * d2 - 5, ts + 112, tt + 72, 128, 384);
    put(&cv[n + 11], 520, 300, 4 * d2 - 3, ts + 64, tt + 74, 384, 128);
    for (i = 0; i < 3; i++)
        *p++ = (GLushort)(n + i);
    for (i = 6; i < 9; i++)
        *p++ = (GLushort)(n + i);
    p = quads(p, 0, (G - 1) / 2);
    for (i = 9; i < 12; i++)
        *p++ = (GLushort)(n + i);
    p = quads(p, (G - 1) / 2, G - 1);
    for (i = 3; i < 6; i++)
        *p++ = (GLushort)(n + i);
    return (int)(p - ci);
}

/* 3x3 chunks from (0, -8) m, 32 m apart. mix: each chunk's base and grain by its place (frame 4). */
static void ground(int w, int fog, int mix)
{
    int col, row;
    glViewport(0, 0, CT_W, CT_H);
    glClearColor(0.62f, 0.70f, 0.80f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, 80, -60, 0, 50, 150);    /* 8 pixels a metre: 4 units a pixel */
    if (fog) {
        static const GLfloat fc[4] = { 0.62f, 0.70f, 0.80f, 1 };
        glFogfv(GL_FOG_COLOR, fc);
        glFogi(GL_FOG_MODE, GL_LINEAR);
        glFogf(GL_FOG_START, 76);       /* (the ground is 80 to 100 m away: a factor of 0.88 to 0.25) */
        glFogf(GL_FOG_END, 108);
        glEnable(GL_FOG);
    }
    if (!mix)
        units(w == 512 ? atlas512 : base128, w, grain256, 8);
    for (row = 0; row < 3; row++)
        for (col = 0; col < 3; col++) {
            const int x0 = 32 * col, z0 = -8 + 32 * row, k = row * 3 + col;
            int n;
            if (mix) {
                w = (k % 3) == 1 ? 128 : 512;
                units(w == 512 ? atlas512 : base128, w, (k / 2) % 2 ? grain64 : grain256, 8);
            }
            n = chunk(col, row, x0, z0, w);
            glMatrixMode(GL_MODELVIEW);
            glLoadIdentity();
            glTranslatef(0, 0, -DIST);
            glRotatef(90, 1, 0, 0);     /* looking down: x right, z down the window, y towards the eye */
            glTranslatef((float)x0, 0, (float)z0);
            glScalef(1.0f / 32, 1.0f / 32, 1.0f / 32);
            arrays(cv);
            glDrawElements(GL_TRIANGLES, n, GL_UNSIGNED_SHORT, ci);
            arrays_off();
        }
    units_off();
    glDisable(GL_FOG);
    glDisable(GL_DEPTH_TEST);
}

/* ---- Fifth Wheel's chunk ----------------------------------------------------------------------------------------- */
static gvtx fwv[FW_VERTS];

static void fw_frame(int fog)
{
    int i;
    for (i = 0; i < FW_VERTS; i++) {
        /* the atlas's coordinates in texels from the position: x across, z and y down (walls not smeared) */
        const int x = fw_pos[i][0], y = fw_pos[i][1], z = fw_pos[i][2];
        fwv[i].x = (GLshort)x, fwv[i].y = (GLshort)y, fwv[i].z = (GLshort)z, fwv[i].pad = 0;
        fwv[i].s = (GLshort)(16 + (x + 147) * 480 / 2438);
        fwv[i].t = (GLshort)(16 + (316 - z + y) * 480 / 3131);
        memcpy(fwv[i].c, fw_rgba[i], 4);
    }
    glViewport(0, 0, CT_W, CT_H);
    glClearColor(0xCF / 255.0f, 0xE6 / 255.0f, 0xF5 / 255.0f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glMatrixMode(GL_PROJECTION);
    glLoadMatrixf(fw_projection);
    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixf(fw_modelview);
    if (fog) {
        static const GLfloat fc[4] = { 0xCF / 255.0f, 0xE6 / 255.0f, 0xF5 / 255.0f, 1 };
        glFogfv(GL_FOG_COLOR, fc);
        glFogi(GL_FOG_MODE, GL_LINEAR);
        glFogf(GL_FOG_START, 10);       /* (the chunk is 12 to 48 m away) */
        glFogf(GL_FOG_END, 70);
        glEnable(GL_FOG);
    }
    units(atlas512, 512, grain256, 1);
    arrays(fwv);
    glDrawElements(GL_TRIANGLES, FW_DRAW_TRIS * 3, GL_UNSIGNED_SHORT, &fw_idx[FW_DRAW_FIRST][0]);
    arrays_off();
    units_off();
    glDisable(GL_FOG);
    glDisable(GL_CULL_FACE);
    glDisable(GL_DEPTH_TEST);
}

/* A frame drawn and saved, or left out where unit 1's environment isn't exact (the game would draw no grain). */
static void frame(const char *name)
{
    if (exact == 0)
        ct_log("CT-SKIP-FRAME %s drawn approximately here (unit 1's GL_DGL_TEXTURE_ENV_EXACT 0)", name);
    else
        ct_frame(name);
}

void ct_run(void)
{
    const char *rend = (const char *)glGetString(GL_RENDERER);
    if (ct_units() < 2) {
        ct_log("CT-SKIP one texture unit: no second map");
        return;
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);     /* (the RGB grain's small levels: rows of 6 and 3 bytes) */
    atlas512 = atlas(512);
    base128 = atlas(128);
    grain256 = grain(256);
    grain64 = grain(64);
    glShadeModel(GL_SMOOTH);
    ground(512, 0, 0);
    frame("t87_0");
    ground(512, 1, 0);
    frame("t87_1");
    ground(128, 0, 0);
    frame("t87_2");
    ground(128, 1, 0);
    frame("t87_3");
    ground(512, 1, 1);
    frame("t87_4");
    fw_frame(0);
    frame("t87_5");
    fw_frame(1);
    frame("t87_6");
    if (exact >= 0 && rend && (strstr(rend, "G400") || strstr(rend, "G450") || strstr(rend, "G550")))
        ct_check("map1_exact", exact == 1, "the G400 family draws unit 1's MODULATE(TEXTURE, PREVIOUS) x2 exactly");
}
