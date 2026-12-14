/* t78: Echoes of the Void's plants eight a draw (EV16, its own vertex program, 2026-12-11): one species' mesh repeated
 * eight times, each copy's vertices carrying a one-hot weight for their copy in coordinate sets 1 and 2 (four
 * components each) and their colour class in set 3; the program gathers each vertex's plant (its foot, frame, scale and
 * shades: 40 local parameters, five a plant) by the weights, lights it by env parameters and colours it by four more
 * locals (88 instructions, no ARL). Positions, normals, set 0 and sets 1-3 one after another in one GL_STATIC_DRAW
 * buffer, the leaves' then the stems' GL_UNSIGNED_SHORT indices in another; each batch of up to eight plants its
 * parameters, then the leaves (alpha-tested) and the stems, a texture bound for each: 20 plants, two batches of eight
 * and one of four. Then four plants with set 3's array off (its current coordinates, glMultiTexCoord4fARB) and four
 * from client memory (no buffers). Frame t78_0. The cards drew these through dgl_prog_fetch a vertex a corner until
 * sets 2-7 were streamed (DGL_TNL_SETS). Skipped without GL_ARB_vertex_program and GL_ARB_vertex_buffer_object. */
#define GL_GLEXT_PROTOTYPES 1
#include "ct.h"
#include <GL/glext.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define VP_N 8                                  /* plants a draw */
#define BLADES 6
#define ROWS 6
#define NV (BLADES * ROWS * 2)                  /* a copy's vertices */
#define NT (BLADES * (ROWS - 1) * 2)            /* a copy's triangles */

static float pos[NV * VP_N][3], nrm[NV * VP_N][3], uv[NV * VP_N][2], wa[NV * VP_N][4], wb[NV * VP_N][4],
             cc[NV * VP_N][4];
static GLushort ileaf[NT * 3 * VP_N], istem[NT * 3 * VP_N];
static int nleaf, nstem;                        /* a copy's triangles of each */

static GLuint make_prog(void)
{
    static char src[8192];
    static const char *const vec[5] = { "at", "ax", "ay", "az", "lk" };
    GLuint p;
    int len, v, i;
    len = snprintf(src, sizeof src,
                   "!!ARBvp1.0\n"
                   "ATTRIB pos = vertex.position;\n"
                   "ATTRIB nrm = vertex.normal;\n"
                   "ATTRIB uv = vertex.texcoord[0];\n"
                   "ATTRIB wa = vertex.texcoord[1];\n"
                   "ATTRIB wb = vertex.texcoord[2];\n"
                   "ATTRIB cc = vertex.texcoord[3];\n"
                   "PARAM I[40] = { program.local[0..39] };\n"
                   "PARAM stem = program.local[40];\n"
                   "PARAM leaf = program.local[41];\n"
                   "PARAM acc = program.local[42];\n"
                   "PARAM dl = program.local[43];\n"
                   "PARAM sun = program.env[0];\n"
                   "PARAM sunc = program.env[1];\n"
                   "PARAM sky = program.env[2];\n"
                   "PARAM KA = { 0.48, 0.52, 0.65, 0.35 };\n"
                   "PARAM KB = { 0.72, 0.56, 0.125, 1.0 };\n"
                   "PARAM KC = { 0.85, 0.15, 0.6, 0.4 };\n"
                   "PARAM KZ = { 0.0, 0.0, 0.0, 0.0 };\n"
                   "PARAM mvp[4] = { state.matrix.mvp };\n"
                   "PARAM mv2 = state.matrix.modelview.row[2];\n"
                   "TEMP at, ax, ay, az, lk, p, t, u, b;\n");
    for (v = 0; v < 5; v++)                     /* the plant's parameters, gathered by the weights */
        for (i = 0; i < VP_N; i++)
            len += snprintf(src + len, sizeof src - (size_t)len,
                            i == 0 ? "MUL %s, I[%d], w%c.%c;\n" : "MAD %s, I[%d], w%c.%c, %s;\n", vec[v], i * 5 + v,
                            i < 4 ? 'a' : 'b', "xyzw"[i & 3], vec[v]);
    len += snprintf(src + len, sizeof src - (size_t)len,
                    "MUL p, ax, pos.x;\n"
                    "MAD p, ay, pos.y, p;\n"
                    "MAD p, az, pos.z, p;\n"
                    "MAD p, p, at.w, at;\n"
                    "MOV p.w, KB.w;\n"
                    "DP4 result.position.x, mvp[0], p;\n"
                    "DP4 result.position.y, mvp[1], p;\n"
                    "DP4 result.position.z, mvp[2], p;\n"
                    "DP4 result.position.w, mvp[3], p;\n"
                    "DP4 t.x, mv2, p;\n"
                    "MOV result.fogcoord.x, -t.x;\n"
                    "MUL p, ax, nrm.x;\n"
                    "MAD p, ay, nrm.y, p;\n"
                    "MAD p, az, nrm.z, p;\n"
                    "DP3 t.x, p, sun;\n"
                    "MAD t.x, t.x, KA.z, KA.w;\n"
                    "MAX t.x, t.x, KZ.x;\n"
                    "MIN t.x, t.x, KB.w;\n"
                    "MUL t.y, pos.y, at.w;\n"
                    "MAX t.y, t.y, KZ.x;\n"
                    "MAD t.y, t.y, KB.y, KB.x;\n"
                    "MIN t.y, t.y, KB.w;\n"
                    "MUL t.z, t.y, KA.x;\n"
                    "MUL t.w, t.x, KA.y;\n"
                    "MUL t.w, t.w, t.y;\n"
                    "MOV u, leaf;\n"
                    "MAD u, dl, lk.z, u;\n"
                    "MUL u, u, lk.x;\n"
                    "MUL b, u, cc.y;\n"
                    "MUL u, acc, lk.x;\n"
                    "MAD b, u, cc.z, b;\n"
                    "MUL u, stem, lk.y;\n"
                    "MAD b, u, cc.x, b;\n"
                    "MUL u, u, KC.w;\n"
                    "MAD b, u, cc.w, b;\n"
                    "MIN b, b, KB.w;\n"
                    "MAD u.x, nrm.y, KC.y, KC.x;\n"
                    "MUL u.x, u.x, t.z;\n"
                    "ADD u.y, KB.w, -nrm.y;\n"
                    "MUL u.y, u.y, KB.z;\n"
                    "MUL u.y, u.y, t.z;\n"
                    "MUL ax, sky, u.x;\n"
                    "MAD ay, b, KC.z, KC.w;\n"
                    "MAD ax, ay, u.y, ax;\n"
                    "MAD ax, sunc, t.w, ax;\n"
                    "MUL result.color.xyz, b, ax;\n"
                    "MOV result.color.w, KB.w;\n"
                    "MOV result.texcoord[0], uv;\n"
                    "END\n");
    glGenProgramsARB(1, &p);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, p);
    glProgramStringARB(GL_VERTEX_PROGRAM_ARB, GL_PROGRAM_FORMAT_ASCII_ARB, (GLsizei)len, src);
    if (glGetError() != GL_NO_ERROR)
        ct_log("program error: %s", (const char *)glGetString(GL_PROGRAM_ERROR_STRING_ARB));
    return p;
}

/* The species: blades around y, each a strip curving out; even blades leaves (class 1, some rows the accent's, 2),
 * odd ones stems (class 0, the top row class 3) */
static void make_mesh(void)
{
    int k, b, r, s, n = 0, t;
    for (b = 0; b < BLADES; b++) {
        const float a = 6.2831853f * (float)b / BLADES + 0.4f, ca = cosf(a), sa = sinf(a);
        for (r = 0; r < ROWS; r++) {
            const float f = (float)r / (ROWS - 1), out = (b & 1 ? 0.25f : 0.9f) * f,
                        up = (b & 1 ? 1.4f : 1.0f) * f - 0.4f * f * f, w = (b & 1 ? 0.05f : 0.18f) * (1 - f * 0.6f);
            for (s = 0; s < 2; s++, n++) {
                const float side = s ? w : -w;
                pos[n][0] = ca * out - sa * side, pos[n][1] = up, pos[n][2] = sa * out + ca * side;
                nrm[n][0] = -ca * 0.5f, nrm[n][1] = 0.85f, nrm[n][2] = -sa * 0.5f;
                uv[n][0] = (float)s, uv[n][1] = f;
                memset(cc[n], 0, sizeof cc[n]);
                cc[n][b & 1 ? (r == ROWS - 1 ? 3 : 0) : (r == 2 || r == 3 ? 2 : 1)] = 1.0f;
            }
        }
    }
    for (k = 1; k < VP_N; k++)                  /* the copies */
        for (n = 0; n < NV; n++) {
            memcpy(pos[k * NV + n], pos[n], sizeof pos[0]);
            memcpy(nrm[k * NV + n], nrm[n], sizeof nrm[0]);
            memcpy(uv[k * NV + n], uv[n], sizeof uv[0]);
            memcpy(cc[k * NV + n], cc[n], sizeof cc[0]);
        }
    memset(wa, 0, sizeof wa);
    memset(wb, 0, sizeof wb);
    for (k = 0; k < VP_N; k++)
        for (n = 0; n < NV; n++)
            (k < 4 ? wa : wb)[k * NV + n][k & 3] = 1.0f;
    nleaf = nstem = 0;
    for (b = 0; b < BLADES; b++)
        *(b & 1 ? &nstem : &nleaf) += (ROWS - 1) * 2;
    for (k = 0; k < VP_N; k++) {                /* the copies one after another, leaves and stems apart */
        int a = 0, c = 0;
        for (b = 0; b < BLADES; b++)
            for (r = 0; r + 1 < ROWS; r++) {
                const int o = k * NV + b * ROWS * 2 + r * 2;
                const int tri[2][3] = { { o, o + 1, o + 3 }, { o, o + 3, o + 2 } };
                for (t = 0; t < 2; t++) {
                    GLushort *d = b & 1 ? &istem[(k * nstem + c++) * 3] : &ileaf[(k * nleaf + a++) * 3];
                    d[0] = (GLushort)tri[t][0], d[1] = (GLushort)tri[t][1], d[2] = (GLushort)tri[t][2];
                }
            }
    }
}

/* Plant i's five parameters into slot k of the batch */
static void plant(int k, int i, float x0, float z0)
{
    const float fx = x0 + (float)(i % 5) * 1.5f + (float)(i / 5) * 0.35f, fz = z0 - (float)(i / 5) * 2.2f;
    const float yaw = (float)i * 0.83f, tilt = 0.15f * sinf((float)i * 1.7f), sc = 0.8f + 0.07f * (float)(i % 6);
    const float cy = cosf(yaw), sy = sinf(yaw), ct = cosf(tilt), st = sinf(tilt);
    const float v[5][4] = { { fx, -1.5f + 0.1f * sinf(fx), fz, sc }, { cy, 0.0f, -sy, 0.0f },
                            { sy * st, ct, cy * st, 0.0f }, { sy * ct, -st, cy * ct, 0.0f },
                            { 0.8f + 0.04f * (float)(i % 5), 0.9f - 0.05f * (float)(i % 3), 0.25f * (float)(i % 4), 0 } };
    int a;
    for (a = 0; a < 5; a++)
        glProgramLocalParameter4fvARB(GL_VERTEX_PROGRAM_ARB, (GLuint)(k * 5 + a), v[a]);
}

/* nb plants from first (batch slots 0..nb-1), leaves then stems; il, is: the indices (offsets in the element buffer,
 * or client memory) */
static void batch(int first, int nb, float x0, float z0, GLuint tleaf, GLuint tbark, const void *il, const void *is)
{
    int k;
    for (k = 0; k < nb; k++)
        plant(k, first + k, x0, z0);
    glBindTexture(GL_TEXTURE_2D, tleaf);
    glEnable(GL_ALPHA_TEST);
    glDrawElements(GL_TRIANGLES, nleaf * 3 * nb, GL_UNSIGNED_SHORT, il);
    glDisable(GL_ALPHA_TEST);
    glBindTexture(GL_TEXTURE_2D, tbark);
    glDrawElements(GL_TRIANGLES, nstem * 3 * nb, GL_UNSIGNED_SHORT, is);
}

/* The arrays: from the buffer bound (vbo: their offsets in it) or client memory */
static void arrays(int vbo, const size_t off[6], int set3)
{
    const void *src[6] = { pos, nrm, uv, wa, wb, cc }, *at[6];
    int a;
    for (a = 0; a < 6; a++)
        at[a] = vbo ? (const void *)((const char *)0 + off[a]) : src[a];
    glVertexPointer(3, GL_FLOAT, 0, at[0]);
    glNormalPointer(GL_FLOAT, 0, at[1]);
    glClientActiveTextureARB(GL_TEXTURE0_ARB);
    glTexCoordPointer(2, GL_FLOAT, 0, at[2]);
    glClientActiveTextureARB(GL_TEXTURE1_ARB);
    glTexCoordPointer(4, GL_FLOAT, 0, at[3]);
    glClientActiveTextureARB(GL_TEXTURE2_ARB);
    glTexCoordPointer(4, GL_FLOAT, 0, at[4]);
    glClientActiveTextureARB(GL_TEXTURE3_ARB);
    glTexCoordPointer(4, GL_FLOAT, 0, at[5]);
    if (set3)
        glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    else
        glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glClientActiveTextureARB(GL_TEXTURE0_ARB);
}

void ct_run(void)
{
    static unsigned char tl[32 * 32 * 4], tb[16 * 16 * 4];
    const size_t len[6] = { sizeof pos, sizeof nrm, sizeof uv, sizeof wa, sizeof wb, sizeof cc };
    const void *src[6] = { pos, nrm, uv, wa, wb, cc };
    size_t off[6], all = 0, il = 0, is = 0;
    GLuint buf[2], prog, tex[2];
    GLint native = -1, sets = 0;
    int i, k;
    if (!ct_has("GL_ARB_vertex_program") || !ct_has("GL_ARB_vertex_buffer_object")) {
        ct_log("CT-SKIP no GL_ARB_vertex_program or GL_ARB_vertex_buffer_object");
        return;
    }
    glGetIntegerv(GL_MAX_TEXTURE_COORDS_ARB, &sets);
    if (sets < 4) {
        ct_log("CT-SKIP %d coordinate sets (4 needed)", (int)sets);
        return;
    }
    make_mesh();
    for (i = 0; i < 32 * 32; i++) {             /* the leaf: opaque inside a tapering shape across u */
        const float u = ((i & 31) + 0.5f) / 32.0f, v = ((i >> 5) + 0.5f) / 32.0f, half = 0.5f * (1.0f - v * v * 0.8f);
        tl[i * 4] = 210, tl[i * 4 + 1] = 235, tl[i * 4 + 2] = 190;
        tl[i * 4 + 3] = (unsigned char)(fabsf(u - 0.5f) < half ? 255 : 0);
    }
    for (i = 0; i < 16 * 16; i++) {             /* the bark: stripes */
        const unsigned char s = (unsigned char)((i >> 4) & 2 ? 150 : 220);
        tb[i * 4] = s, tb[i * 4 + 1] = (unsigned char)(s - 30), tb[i * 4 + 2] = (unsigned char)(s - 70), tb[i * 4 + 3] = 255;
    }
    glGenTextures(2, tex);
    glBindTexture(GL_TEXTURE_2D, tex[0]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 32, 32, 0, GL_RGBA, GL_UNSIGNED_BYTE, tl);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP);
    glBindTexture(GL_TEXTURE_2D, tex[1]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, tb);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glEnable(GL_TEXTURE_2D);
    glAlphaFunc(GL_GREATER, 0.5f);

    /* the buffers: the arrays one after another; the leaves' indices, then the stems' */
    glGenBuffersARB(2, buf);
    for (k = 0; k < 6; k++)
        off[k] = all, all += len[k];
    glBindBufferARB(GL_ARRAY_BUFFER_ARB, buf[0]);
    glBufferDataARB(GL_ARRAY_BUFFER_ARB, (GLsizeiptrARB)all, NULL, GL_STATIC_DRAW_ARB);
    for (k = 0; k < 6; k++)
        glBufferSubDataARB(GL_ARRAY_BUFFER_ARB, (GLintptrARB)off[k], (GLsizeiptrARB)len[k], src[k]);
    il = sizeof(GLushort) * (size_t)nleaf * 3 * VP_N, is = sizeof(GLushort) * (size_t)nstem * 3 * VP_N;
    glBindBufferARB(GL_ELEMENT_ARRAY_BUFFER_ARB, buf[1]);
    glBufferDataARB(GL_ELEMENT_ARRAY_BUFFER_ARB, (GLsizeiptrARB)(il + is), NULL, GL_STATIC_DRAW_ARB);
    glBufferSubDataARB(GL_ELEMENT_ARRAY_BUFFER_ARB, 0, (GLsizeiptrARB)il, ileaf);
    glBufferSubDataARB(GL_ELEMENT_ARRAY_BUFFER_ARB, (GLintptrARB)il, (GLsizeiptrARB)is, istem);

    prog = make_prog();
    glGetProgramivARB(GL_VERTEX_PROGRAM_ARB, GL_PROGRAM_UNDER_NATIVE_LIMITS_ARB, &native);
    ct_check("native", native == 1, "under the native limits: %d", (int)native);
    {
        const float sx = 0.4f, sy = 0.8f, sz = -0.45f, l = sqrtf(sx * sx + sy * sy + sz * sz);
        glProgramEnvParameter4fARB(GL_VERTEX_PROGRAM_ARB, 0, sx / l, sy / l, sz / l, 0.0f);
        glProgramEnvParameter4fARB(GL_VERTEX_PROGRAM_ARB, 1, 0.95f, 0.9f, 0.75f, 0.0f);
        glProgramEnvParameter4fARB(GL_VERTEX_PROGRAM_ARB, 2, 0.55f, 0.65f, 0.85f, 0.0f);
    }
    glProgramLocalParameter4fARB(GL_VERTEX_PROGRAM_ARB, 40, 0.45f, 0.32f, 0.2f, 0);    /* stem, leaf, accent, */
    glProgramLocalParameter4fARB(GL_VERTEX_PROGRAM_ARB, 41, 0.3f, 0.7f, 0.25f, 0);     /* accent - leaf */
    glProgramLocalParameter4fARB(GL_VERTEX_PROGRAM_ARB, 42, 0.9f, 0.55f, 0.2f, 0);
    glProgramLocalParameter4fARB(GL_VERTEX_PROGRAM_ARB, 43, 0.6f, -0.15f, -0.05f, 0);

    glClearColor(0.5f, 0.62f, 0.8f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-0.8, 0.8, -0.6, 0.6, 1, 60);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glRotatef(10.0f, 1, 0, 0);                  /* (the camera's rotation alone: positions are camera-relative) */
    glRotatef(-6.0f, 0, 1, 0);
    glEnable(GL_VERTEX_PROGRAM_ARB);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_NORMAL_ARRAY);
    for (k = 0; k < 4; k++) {
        glClientActiveTextureARB(GL_TEXTURE0_ARB + k);
        glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    }
    glClientActiveTextureARB(GL_TEXTURE0_ARB);

    /* 1. 20 plants from the buffers: batches of 8, 8 and 4 */
    arrays(1, off, 1);
    for (i = 0; i < 20; i += VP_N)
        batch(i, 20 - i < VP_N ? 20 - i : VP_N, -7.0f, -3.0f, tex[0], tex[1], (const void *)0, (const void *)il);
    /* 2. four more with set 3's array off: every vertex the stems' accent class (its current coordinates) */
    arrays(1, off, 0);
    glMultiTexCoord4fARB(GL_TEXTURE3_ARB, 0.0f, 0.0f, 0.0f, 1.0f);
    batch(20, 4, 1.5f, -1.0f, tex[0], tex[1], (const void *)0, (const void *)il);
    /* 3. four from client memory */
    glBindBufferARB(GL_ARRAY_BUFFER_ARB, 0);
    glBindBufferARB(GL_ELEMENT_ARRAY_BUFFER_ARB, 0);
    arrays(0, off, 1);
    batch(24, 4, -9.0f, -2.0f, tex[0], tex[1], ileaf, istem);

    glDisable(GL_VERTEX_PROGRAM_ARB);
    for (k = 3; k >= 0; k--) {
        glClientActiveTextureARB(GL_TEXTURE0_ARB + k);
        glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    }
    glDisableClientState(GL_NORMAL_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_TEXTURE_2D);
    ct_frame("t78_0");
    glDeleteProgramsARB(1, &prog);
    glDeleteBuffersARB(2, buf);
    glDeleteTextures(2, tex);
}
