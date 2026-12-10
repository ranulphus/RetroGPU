/* t76: alpha-0 fragments under GL_SRC_ALPHA blending (gl/docs/backend-interface.md, "Alpha-0 fragments"). Soft clouds
 * over a sky: textured quads whose texels' alpha is exactly 0 near their edges, blended (GL_SRC_ALPHA with
 * GL_ONE_MINUS_SRC_ALPHA, and with GL_ONE), depth writes off. By GL's rules a source alpha of 0 leaves the colour
 * buffer as it was; a card that dithers every blended pixel at 16 bits re-quantises it instead, and the whole quad
 * shows as a faint rectangle (+4 in red and green on a G400). DOS-GL discards those fragments by an implicit alpha
 * test where that is GL-equivalent.
 *
 * Frame 0 (t76_0): the sky, read back; then the clouds (four over a depth test with writes off, two additive with no
 * depth test, one untextured quad of vertex alpha 0). Every pixel whose texels are all alpha 0 (the bilinear
 * footprint and a texel's margin round it) must be the sky's, bit for bit (HX-TEST alpha0).
 *
 * Frame 1 (t76_1): depth writes on, where the discard must NOT happen: GL writes the depth of alpha-0 fragments. The
 * clouds at z 0.5, then an opaque red quad behind them (z -0.5, GL_LESS) over the whole window: no red inside a
 * cloud's quad (HX-TEST zwrite), red around them (HX-TEST zwrite-red).
 *
 * Then, with GL_ARB_occlusion_query: a cloud quad counted unblended, blended with depth writes off, and additive
 * with no depth test: the same count each time, the quad's area (HX-TEST query). (Not where the extension isn't.) */
#define GL_GLEXT_PROTOTYPES 1
#include "ct.h"
#include <GL/glext.h>
#include <stdlib.h>

#define TS 64                                   /* (the cloud texture's size) */
#define RAD 22                                  /* (texels at this distance from its centre or more: alpha 0) */

static unsigned char tex[TS * TS * 4];
static unsigned char sky[CT_W * CT_H * 4], got[CT_W * CT_H * 4];
static unsigned char maychange[CT_W * CT_H];

typedef struct { float x, y, w, h, a; } cloud;

static void make_texture(void)
{
    int x, y;
    for (y = 0; y < TS; y++)
        for (x = 0; x < TS; x++) {
            const float dx = x - (TS - 1) * 0.5f, dy = y - (TS - 1) * 0.5f, d2 = dx * dx + dy * dy;
            unsigned char *t = &tex[(y * TS + x) * 4];
            int a = 0;
            if (d2 < 12 * 12)
                a = 200;
            else if (d2 < RAD * RAD) {
                float d = 12, s;
                for (s = 6; s > 1.0f / 64; s *= 0.5f)       /* (the square root, by halving: no libm needed) */
                    if ((d + s) * (d + s) <= d2)
                        d += s;
                a = (int)(200 * (RAD - d) / (RAD - 12));
                if (a < 1)
                    a = 1;
            }
            t[0] = t[1] = t[2] = 255;           /* (white: any blend of a texel where alpha isn't 0 shows) */
            t[3] = (unsigned char)a;
        }
}

static void quad(const cloud *c, float z)
{
    glColor4f(1, 1, 1, c->a);
    glBegin(GL_QUADS);
    glTexCoord2f(0, 0); glVertex3f(c->x, c->y, z);
    glTexCoord2f(1, 0); glVertex3f(c->x + c->w, c->y, z);
    glTexCoord2f(1, 1); glVertex3f(c->x + c->w, c->y + c->h, z);
    glTexCoord2f(0, 1); glVertex3f(c->x, c->y + c->h, z);
    glEnd();
}

static void draw_sky(void)
{
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glBegin(GL_QUADS);
    glColor3f(0.55f, 0.70f, 0.95f); glVertex2f(0, 0); glVertex2f(CT_W, 0);
    glColor3f(0.15f, 0.30f, 0.70f); glVertex2f(CT_W, CT_H); glVertex2f(0, CT_H);
    glEnd();
}

/* The pixels a cloud's texels with alpha above 0 may reach: the bilinear footprint of each pixel's centre, a texel's
 * margin round it, and a pixel's round the quad. */
static void mark(const cloud *c)
{
    int px, py;
    for (py = (int)c->y - 1; py <= (int)(c->y + c->h) + 1; py++)
        for (px = (int)c->x - 1; px <= (int)(c->x + c->w) + 1; px++) {
            float u = (px + 0.5f - c->x) / c->w * TS - 0.5f, v = (py + 0.5f - c->y) / c->h * TS - 0.5f;
            int i, j, i0 = (int)(u + 2) - 3, j0 = (int)(v + 2) - 3, any = 0;   /* (floor - 1: u >= -2.5) */
            if (px < 0 || py < 0 || px >= CT_W || py >= CT_H)
                continue;
            for (j = j0; j <= j0 + 3 && !any; j++)
                for (i = i0; i <= i0 + 3 && !any; i++) {
                    int ci = i < 0 ? 0 : i >= TS ? TS - 1 : i, cj = j < 0 ? 0 : j >= TS ? TS - 1 : j;
                    any = tex[(cj * TS + ci) * 4 + 3] != 0;
                }
            if (any)
                maychange[py * CT_W + px] = 1;
        }
}

static int is_red(const unsigned char *p) { return p[0] > 200 && p[1] < 60 && p[2] < 60; }

void ct_run(void)
{
    static const cloud over[4] = { { 40, 300, 128, 128, 1 }, { 120, 250, 192, 128, 1 }, { 380, 320, 160, 96, 1 },
                                   { 420, 60, 128, 128, 0.6f } };
    static const cloud add[2] = { { 60, 60, 128, 128, 1 }, { 230, 40, 128, 192, 1 } };
    GLuint t;
    int i, n, bad = 0, worst = 0, first = -1, red_in = 0, red_out = 0;
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    make_texture();
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, TS, TS, 0, GL_RGBA, GL_UNSIGNED_BYTE, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);

    /* Frame 0: depth writes off */
    glClearColor(0, 0, 0, 1);
    glClearDepth(1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    draw_sky();
    glReadPixels(0, 0, CT_W, CT_H, GL_RGBA, GL_UNSIGNED_BYTE, sky);
    glEnable(GL_TEXTURE_2D);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    for (i = 0; i < 4; i++) {
        quad(&over[i], 0);
        mark(&over[i]);
    }
    glDisable(GL_DEPTH_TEST);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE);
    for (i = 0; i < 2; i++) {
        quad(&add[i], 0);
        mark(&add[i]);
    }
    glDisable(GL_TEXTURE_2D);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glBegin(GL_QUADS);                          /* (untextured, vertex alpha 0: nothing to mark) */
    glColor4f(1, 1, 1, 0); glVertex2f(300, 180); glVertex2f(400, 180); glVertex2f(400, 280); glVertex2f(300, 280);
    glEnd();
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glReadPixels(0, 0, CT_W, CT_H, GL_RGBA, GL_UNSIGNED_BYTE, got);
    for (i = n = 0; i < CT_W * CT_H; i++) {
        int k;
        if (maychange[i])
            continue;
        n++;
        for (k = 0; k < 3; k++) {
            const int d = abs(got[i * 4 + k] - sky[i * 4 + k]);
            if (d) {
                if (!bad++)
                    first = i;
                if (d > worst)
                    worst = d;
                break;
            }
        }
    }
    if (first >= 0)
        ct_log("t76_0: first changed pixel (%d, %d): %d %d %d, the sky %d %d %d", first % CT_W, first / CT_W,
               got[first * 4], got[first * 4 + 1], got[first * 4 + 2], sky[first * 4], sky[first * 4 + 1],
               sky[first * 4 + 2]);
    ct_check("alpha0", bad == 0, "%d of %d pixels under alpha-0 texels changed (worst by %d)", bad, n, worst);
    ct_frame("t76_0");

    /* Frame 1: depth writes on: alpha-0 fragments still write depth, so red behind the clouds stays hidden */
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    draw_sky();
    glEnable(GL_TEXTURE_2D);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    for (i = 0; i < 3; i++)
        quad(&over[i], 0.5f);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_BLEND);
    glColor3f(1, 0, 0);
    glBegin(GL_QUADS);
    glVertex3f(20, 20, -0.5f); glVertex3f(620, 20, -0.5f); glVertex3f(620, 460, -0.5f); glVertex3f(20, 460, -0.5f);
    glEnd();
    glDisable(GL_DEPTH_TEST);
    glReadPixels(0, 0, CT_W, CT_H, GL_RGBA, GL_UNSIGNED_BYTE, got);
    for (i = 0; i < CT_W * CT_H; i++) {
        const int px = i % CT_W, py = i / CT_W;
        int k, in = 0;
        for (k = 0; k < 3; k++)
            in |= px >= over[k].x + 1 && px < over[k].x + over[k].w - 1 && py >= over[k].y + 1 &&
                  py < over[k].y + over[k].h - 1;
        if (is_red(&got[i * 4])) {
            if (in)
                red_in++;
            else
                red_out++;
        }
    }
    ct_check("zwrite", red_in == 0, "%d red pixels inside the clouds' quads (their alpha-0 fragments write depth)",
             red_in);
    ct_check("zwrite-red", red_out > 100000, "%d red pixels round them", red_out);
    ct_frame("t76_1");

    /* Occlusion queries: alpha-0 fragments are counted (they pass the depth test) */
    if (!ct_has("GL_ARB_occlusion_query"))
        ct_log("no GL_ARB_occlusion_query: the query checks skipped");
    else {
        static const cloud c = { 256, 176, 128, 128, 1 };
        GLuint q[3], r[3] = { 0, 0, 0 };
        glClear(GL_DEPTH_BUFFER_BIT);
        glGenQueriesARB(3, q);
        glEnable(GL_TEXTURE_2D);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glDepthMask(GL_FALSE);
        glBeginQueryARB(GL_SAMPLES_PASSED_ARB, q[0]);           /* (unblended) */
        quad(&c, 0);
        glEndQueryARB(GL_SAMPLES_PASSED_ARB);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glBeginQueryARB(GL_SAMPLES_PASSED_ARB, q[1]);           /* (blended, depth writes off) */
        quad(&c, 0);
        glEndQueryARB(GL_SAMPLES_PASSED_ARB);
        glDisable(GL_DEPTH_TEST);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE);
        glBeginQueryARB(GL_SAMPLES_PASSED_ARB, q[2]);           /* (additive, no depth test) */
        quad(&c, 0);
        glEndQueryARB(GL_SAMPLES_PASSED_ARB);
        glDisable(GL_BLEND);
        glDisable(GL_TEXTURE_2D);
        glDepthMask(GL_TRUE);
        for (i = 0; i < 3; i++)
            glGetQueryObjectuivARB(q[i], GL_QUERY_RESULT_ARB, &r[i]);
        ct_log("query: %u unblended, %u blended, %u additive", (unsigned)r[0], (unsigned)r[1], (unsigned)r[2]);
        ct_check("query", r[0] == 128 * 128 && r[1] == r[0] && r[2] == r[0],
                 "%u, %u and %u samples (the quad's %d each)", (unsigned)r[0], (unsigned)r[1], (unsigned)r[2],
                 128 * 128);
        glDeleteQueriesARB(3, q);
    }
    glDeleteTextures(1, &t);
}
