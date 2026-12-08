/* plants - Echoes of the Void's question (2026-12-08): what 300 instanced plants a frame cost through an ARB vertex
 * program (one species' mesh in kept buffers: 112 vertices, 288 indices; each plant four glProgramLocalParameter4fARB
 * and one glDrawElements) against the same 33,600 vertices built by the CPU into one batch each frame (Echoes'
 * emit_ix: the program's sums, the fixed function drawing them). Both the same picture: the camera's rotation as the
 * modelview, the leaves' alpha from a texture, alpha tested. --frames N each way (default 300), vsync off; the
 * frames a second as HX-STAT lines ("plants vp ...", then "plants cpu ..."). With DGL_TNL=0 the vertex program runs
 * on the CPU's path too. */
#define GL_GLEXT_PROTOTYPES 1
#include "hx.h"
#include <GL/gl.h>
#include <GL/glext.h>
#include <GL/dosgl.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const char vp_plant[] =
    "!!ARBvp1.0\n"
    "ATTRIB pos = vertex.position;\n"
    "ATTRIB nrm = vertex.normal;\n"
    "ATTRIB col = vertex.color;\n"
    "ATTRIB uv = vertex.texcoord[0];\n"
    "PARAM at = program.local[0];\n"
    "PARAM ax = program.local[1];\n"
    "PARAM ay = program.local[2];\n"
    "PARAM az = program.local[3];\n"
    "PARAM sun = program.env[0];\n"
    "PARAM lit = program.env[1];\n"
    "PARAM one = { 1.0, 1.0, 1.0, 1.0 };\n"
    "PARAM zero = { 0.0, 0.0, 0.0, 0.0 };\n"
    "PARAM mvp[4] = { state.matrix.mvp };\n"
    "TEMP p, n, d;\n"
    "MUL p, ax, pos.x;\n"
    "MAD p, ay, pos.y, p;\n"
    "MAD p, az, pos.z, p;\n"
    "MAD p, p, at.w, at;\n"
    "MOV p.w, one.x;\n"
    "DP4 result.position.x, mvp[0], p;\n"
    "DP4 result.position.y, mvp[1], p;\n"
    "DP4 result.position.z, mvp[2], p;\n"
    "DP4 result.position.w, mvp[3], p;\n"
    "MUL n, ax, nrm.x;\n"
    "MAD n, ay, nrm.y, n;\n"
    "MAD n, az, nrm.z, n;\n"
    "DP3 d.x, n, sun;\n"
    "MAD d.x, d.x, lit.z, lit.w;\n"
    "MAX d.x, d.x, zero.x;\n"
    "MIN d.x, d.x, one.x;\n"
    "MAD d.x, d.x, lit.y, lit.x;\n"
    "MUL result.color.xyz, col, d.x;\n"
    "MOV result.color.w, col.w;\n"
    "MOV result.texcoord[0], uv;\n"
    "END\n";

#define BLADES 8
#define ROWS 7
#define NV (BLADES * ROWS * 2)
#define NI (BLADES * (ROWS - 1) * 6)
#define PLANTS 300

typedef struct { float x, y, z, nx, ny, nz; unsigned char c[4]; float u, v; } vert;
typedef struct { float at[4], ax[3], ay[3], az[3]; } plant;

static vert mesh[NV];
static GLushort ind[NI];
static plant plants[PLANTS];
static float sun[3];
static const float lit[4] = { 0.48f, 0.52f, 0.65f, 0.35f };
/* the CPU's batch: every plant's vertices placed and lit, one draw */
static float bpos[PLANTS * NV][3], buv[PLANTS * NV][2];
static unsigned char bcol[PLANTS * NV][4];
static GLushort bind[PLANTS * NI];

static void make(void)
{
    int b, r, n = 0, k = 0, i;
    for (b = 0; b < BLADES; b++) {
        const float a = 6.2831853f * (float)b / BLADES + 0.3f, ca = cosf(a), sa = sinf(a);
        for (r = 0; r < ROWS; r++) {
            const float t = (float)r / (ROWS - 1), out = 0.9f * t, up = 1.1f * t - 0.55f * t * t, w = 0.16f * (1 - t * 0.7f);
            int s;
            for (s = 0; s < 2; s++) {
                vert *m = &mesh[n++];
                const float side = s ? w : -w;
                m->x = ca * out - sa * side, m->y = up, m->z = sa * out + ca * side;
                m->nx = -ca * 0.5f, m->ny = 0.85f, m->nz = -sa * 0.5f;
                m->c[0] = (unsigned char)(40 + 60 * t), m->c[1] = (unsigned char)(120 + 100 * t);
                m->c[2] = (unsigned char)(30 + 20 * b), m->c[3] = 255;
                m->u = (float)s, m->v = t;
            }
        }
        for (r = 0; r + 1 < ROWS; r++) {
            const GLushort o = (GLushort)(b * ROWS * 2 + r * 2);
            ind[k++] = o, ind[k++] = (GLushort)(o + 1), ind[k++] = (GLushort)(o + 3);
            ind[k++] = o, ind[k++] = (GLushort)(o + 3), ind[k++] = (GLushort)(o + 2);
        }
    }
    for (i = 0; i < PLANTS; i++) {
        plant *p = &plants[i];
        const float yaw = (float)i * 0.71f, tilt = 0.12f * sinf((float)i * 1.3f), cy = cosf(yaw), sy = sinf(yaw);
        const float ct = cosf(tilt), st = sinf(tilt);
        p->at[0] = -9.0f + (float)(i % 20) * 0.95f, p->at[1] = -1.6f, p->at[2] = -3.0f - (float)(i / 20) * 1.6f;
        p->at[3] = 0.6f + 0.05f * (float)(i % 9);
        p->ax[0] = cy, p->ax[1] = 0, p->ax[2] = -sy;
        p->ay[0] = sy * st, p->ay[1] = ct, p->ay[2] = cy * st;
        p->az[0] = sy * ct, p->az[1] = -st, p->az[2] = cy * ct;
    }
    {
        const float x = 0.4f, y = 0.8f, z = -0.45f, l = sqrtf(x * x + y * y + z * z);
        sun[0] = x / l, sun[1] = y / l, sun[2] = z / l;
    }
    for (i = 0; i < PLANTS; i++)
        for (k = 0; k < NI; k++)
            bind[i * NI + k] = (GLushort)(i * NV + ind[k]);
}

/* Echoes' emit_ix: the program's sums by the CPU, every vertex of every plant */
static void cpu_batch(void)
{
    int i, v, c;
    for (i = 0; i < PLANTS; i++) {
        const plant *p = &plants[i];
        for (v = 0; v < NV; v++) {
            const vert *m = &mesh[v];
            const int o = i * NV + v;
            float n[3], d;
            for (c = 0; c < 3; c++) {
                bpos[o][c] = (p->ax[c] * m->x + p->ay[c] * m->y + p->az[c] * m->z) * p->at[3] + p->at[c];
                n[c] = p->ax[c] * m->nx + p->ay[c] * m->ny + p->az[c] * m->nz;
            }
            d = (n[0] * sun[0] + n[1] * sun[1] + n[2] * sun[2]) * lit[2] + lit[3];
            d = (d < 0 ? 0 : d > 1 ? 1 : d) * lit[1] + lit[0];
            for (c = 0; c < 3; c++) {
                const float x = m->c[c] * d;
                bcol[o][c] = (unsigned char)(x > 255 ? 255 : x);
            }
            bcol[o][3] = m->c[3];
            buv[o][0] = m->u, buv[o][1] = m->v;
        }
    }
}

static void scene_begin(void)
{
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glRotatef(12.0f, 1, 0, 0);
    glRotatef(-8.0f, 0, 1, 0);
}

int main(int argc, char **argv)
{
    static unsigned char tex[32 * 32 * 4];
    GLuint buf[2], prog, tx;
    GLint native = -1;
    int k, f, i;
    hx_init(argc, argv, "plants");
    if (hx_args.frames <= 0)
        hx_args.frames = 300;
    if (dglInit(NULL) != 0) {
        hx_test("init", 0, "%s", dglGetErrorString());
        hx_done(HX_INIT_FAILED);
    }
    dglSetVSync(0);
    if (!strstr((const char *)glGetString(GL_EXTENSIONS), "GL_ARB_vertex_program ")) {
        hx_log("PLANTS no GL_ARB_vertex_program here");
        hx_done(0);
    }
    make();
    for (i = 0; i < 32 * 32; i++) {
        const float u = ((i & 31) + 0.5f) / 32.0f, v = ((i >> 5) + 0.5f) / 32.0f, half = 0.5f * (1.0f - v * v);
        tex[i * 4] = 200, tex[i * 4 + 1] = 230, tex[i * 4 + 2] = 180;
        tex[i * 4 + 3] = (unsigned char)(fabsf(u - 0.5f) < half ? 255 : 0);
    }
    glGenTextures(1, &tx);
    glBindTexture(GL_TEXTURE_2D, tx);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 32, 32, 0, GL_RGBA, GL_UNSIGNED_BYTE, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glEnable(GL_TEXTURE_2D);
    glAlphaFunc(GL_GREATER, 0.5f);
    glEnable(GL_ALPHA_TEST);
    glEnable(GL_DEPTH_TEST);
    glClearColor(0.45f, 0.6f, 0.8f, 1);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-0.8, 0.8, -0.6, 0.6, 1, 60);

    glGenBuffersARB(2, buf);
    glBindBufferARB(GL_ARRAY_BUFFER_ARB, buf[0]);
    glBufferDataARB(GL_ARRAY_BUFFER_ARB, sizeof mesh, mesh, GL_STATIC_DRAW_ARB);
    glBindBufferARB(GL_ELEMENT_ARRAY_BUFFER_ARB, buf[1]);
    glBufferDataARB(GL_ELEMENT_ARRAY_BUFFER_ARB, sizeof ind, ind, GL_STATIC_DRAW_ARB);
    glGenProgramsARB(1, &prog);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, prog);
    glProgramStringARB(GL_VERTEX_PROGRAM_ARB, GL_PROGRAM_FORMAT_ASCII_ARB, (GLsizei)strlen(vp_plant), vp_plant);
    hx_test("load", glGetError() == GL_NO_ERROR, "%s", (const char *)glGetString(GL_PROGRAM_ERROR_STRING_ARB));
    glGetProgramivARB(GL_VERTEX_PROGRAM_ARB, GL_PROGRAM_UNDER_NATIVE_LIMITS_ARB, &native);
    hx_stat("plants native=%d", (int)native);
    glProgramEnvParameter4fARB(GL_VERTEX_PROGRAM_ARB, 0, sun[0], sun[1], sun[2], 0.0f);
    glProgramEnvParameter4fARB(GL_VERTEX_PROGRAM_ARB, 1, lit[0], lit[1], lit[2], lit[3]);

    for (k = 0; k < 2; k++) {
        uclock_t t0 = uclock();
        double s;
        for (f = 0; f < hx_args.frames; f++) {
            scene_begin();
            if (k == 0) {                       /* the vertex program: 300 draws from the kept buffers */
                glBindBufferARB(GL_ARRAY_BUFFER_ARB, buf[0]);
                glBindBufferARB(GL_ELEMENT_ARRAY_BUFFER_ARB, buf[1]);
                glEnableClientState(GL_VERTEX_ARRAY);
                glEnableClientState(GL_NORMAL_ARRAY);
                glEnableClientState(GL_COLOR_ARRAY);
                glEnableClientState(GL_TEXTURE_COORD_ARRAY);
                glVertexPointer(3, GL_FLOAT, sizeof(vert), (const void *)0);
                glNormalPointer(GL_FLOAT, sizeof(vert), (const void *)12);
                glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(vert), (const void *)24);
                glTexCoordPointer(2, GL_FLOAT, sizeof(vert), (const void *)28);
                glEnable(GL_VERTEX_PROGRAM_ARB);
                for (i = 0; i < PLANTS; i++) {
                    const plant *p = &plants[i];
                    glProgramLocalParameter4fARB(GL_VERTEX_PROGRAM_ARB, 0, p->at[0], p->at[1], p->at[2], p->at[3]);
                    glProgramLocalParameter4fARB(GL_VERTEX_PROGRAM_ARB, 1, p->ax[0], p->ax[1], p->ax[2], 0);
                    glProgramLocalParameter4fARB(GL_VERTEX_PROGRAM_ARB, 2, p->ay[0], p->ay[1], p->ay[2], 0);
                    glProgramLocalParameter4fARB(GL_VERTEX_PROGRAM_ARB, 3, p->az[0], p->az[1], p->az[2], 0);
                    glDrawElements(GL_TRIANGLES, NI, GL_UNSIGNED_SHORT, (const void *)0);
                }
                glDisable(GL_VERTEX_PROGRAM_ARB);
                glDisableClientState(GL_NORMAL_ARRAY);
                glBindBufferARB(GL_ARRAY_BUFFER_ARB, 0);
                glBindBufferARB(GL_ELEMENT_ARRAY_BUFFER_ARB, 0);
            } else {                            /* the CPU's batch, built each frame, one draw */
                cpu_batch();
                glEnableClientState(GL_VERTEX_ARRAY);
                glEnableClientState(GL_COLOR_ARRAY);
                glEnableClientState(GL_TEXTURE_COORD_ARRAY);
                glVertexPointer(3, GL_FLOAT, 0, bpos);
                glColorPointer(4, GL_UNSIGNED_BYTE, 0, bcol);
                glTexCoordPointer(2, GL_FLOAT, 0, buv);
                glDrawElements(GL_TRIANGLES, PLANTS * NI, GL_UNSIGNED_SHORT, bind);
            }
            if (f < hx_args.frames - 1 || k == 0)
                dglSwapBuffers();
        }
        s = (double)(uclock() - t0) / UCLOCKS_PER_SEC;
        hx_stat("plants %s frames=%d seconds=%.3f fps=%.1f ms=%.3f", k ? "cpu" : "vp", f, s, f / (s > 0 ? s : 1),
                s * 1000.0 / (f > 0 ? f : 1));
    }
    hx_test("gl-errors", glGetError() == GL_NO_ERROR, "");
    hx_snap_screen("plants");
    dglShutdown();
    hx_done(0);
    return 0;
}
