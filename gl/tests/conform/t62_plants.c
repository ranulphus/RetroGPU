/* t62: Echoes of the Void's plants, instanced by an ARB vertex program (D7; Echoes' own program, 2026-12-08). One
 * species' mesh (8 blades of 7 rows, 112 vertices: position, normal, colour, texture coordinate 0; 288 indices) in
 * GL_STATIC_DRAW buffers, kept; 40 plants, each one glDrawElements after four glProgramLocalParameter4fARB (its foot,
 * camera-relative, w its scale; its frame's three axes); the sun and the light's terms in env parameters. The
 * modelview is the camera's rotation alone. The leaves' alpha from a texture by the program's coordinates, alpha
 * tested. (Echoes' MAD_SAT is a fragment program's suffix: the clamp here by MAX and MIN, as ARB_vertex_program has it.) Frame t62_0. The test's own check: GL_PROGRAM_UNDER_NATIVE_LIMITS_ARB is 1. Skipped without
 * GL_ARB_vertex_program and GL_ARB_vertex_buffer_object. */
#define GL_GLEXT_PROTOTYPES 1
#include "ct.h"
#include <GL/glext.h>
#include <math.h>
#include <string.h>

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
    "MAX d.x, d.x, zero.x;\n"                  /* (ARB_vertex_program has no _SAT: the clamp by MAX and MIN) */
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

typedef struct { float x, y, z, nx, ny, nz; unsigned char c[4]; float u, v; } vert;

void ct_run(void)
{
    static vert mesh[NV];
    static GLushort ind[NI];
    static unsigned char tex[32 * 32 * 4];
    GLuint buf[2], prog, tx;
    GLint native = -1;
    int b, r, n = 0, k = 0, i;
    if (!ct_has("GL_ARB_vertex_program") || !ct_has("GL_ARB_vertex_buffer_object")) {
        ct_log("CT-SKIP no GL_ARB_vertex_program or GL_ARB_vertex_buffer_object");
        return;
    }
    /* the species: blades around y, each a strip curving out and down, its face's normal */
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
    /* the leaf: opaque inside a tapering shape across u, clear outside */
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
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glEnable(GL_TEXTURE_2D);
    glAlphaFunc(GL_GREATER, 0.5f);
    glEnable(GL_ALPHA_TEST);

    glGenBuffersARB(2, buf);
    glBindBufferARB(GL_ARRAY_BUFFER_ARB, buf[0]);
    glBufferDataARB(GL_ARRAY_BUFFER_ARB, sizeof mesh, mesh, GL_STATIC_DRAW_ARB);
    glBindBufferARB(GL_ELEMENT_ARRAY_BUFFER_ARB, buf[1]);
    glBufferDataARB(GL_ELEMENT_ARRAY_BUFFER_ARB, sizeof ind, ind, GL_STATIC_DRAW_ARB);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_NORMAL_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glVertexPointer(3, GL_FLOAT, sizeof(vert), (const void *)0);
    glNormalPointer(GL_FLOAT, sizeof(vert), (const void *)12);
    glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(vert), (const void *)24);
    glTexCoordPointer(2, GL_FLOAT, sizeof(vert), (const void *)28);

    glGenProgramsARB(1, &prog);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, prog);
    glProgramStringARB(GL_VERTEX_PROGRAM_ARB, GL_PROGRAM_FORMAT_ASCII_ARB, (GLsizei)strlen(vp_plant), vp_plant);
    if (glGetError() != GL_NO_ERROR)
        ct_log("program error: %s", (const char *)glGetString(GL_PROGRAM_ERROR_STRING_ARB));
    glGetProgramivARB(GL_VERTEX_PROGRAM_ARB, GL_PROGRAM_UNDER_NATIVE_LIMITS_ARB, &native);
    ct_check("native", native == 1, "under the native limits: %d", (int)native);
    {
        const float sx = 0.4f, sy = 0.8f, sz = -0.45f, l = sqrtf(sx * sx + sy * sy + sz * sz);
        glProgramEnvParameter4fARB(GL_VERTEX_PROGRAM_ARB, 0, sx / l, sy / l, sz / l, 0.0f);
        glProgramEnvParameter4fARB(GL_VERTEX_PROGRAM_ARB, 1, 0.48f, 0.52f, 0.65f, 0.35f);
    }

    glClearColor(0.45f, 0.6f, 0.8f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-0.8, 0.8, -0.6, 0.6, 1, 60);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glRotatef(12.0f, 1, 0, 0);                  /* (the camera's rotation alone: positions are camera-relative) */
    glRotatef(-8.0f, 0, 1, 0);
    glEnable(GL_VERTEX_PROGRAM_ARB);
    for (i = 0; i < 40; i++) {
        const float fx = -6.0f + (float)(i % 8) * 1.7f + (float)(i / 8) * 0.4f, fz = -3.5f - (float)(i / 8) * 2.6f;
        const float yaw = (float)i * 0.71f, tilt = 0.12f * sinf((float)i * 1.3f), sc = 0.7f + 0.08f * (float)(i % 7);
        const float cy = cosf(yaw), sy = sinf(yaw), ct = cosf(tilt), st = sinf(tilt);
        /* the frame: yawed about y, tilted about x (the ground's slope) */
        glProgramLocalParameter4fARB(GL_VERTEX_PROGRAM_ARB, 0, fx, -1.6f + 0.1f * sinf(fx), fz, sc);
        glProgramLocalParameter4fARB(GL_VERTEX_PROGRAM_ARB, 1, cy, 0.0f, -sy, 0.0f);
        glProgramLocalParameter4fARB(GL_VERTEX_PROGRAM_ARB, 2, sy * st, ct, cy * st, 0.0f);
        glProgramLocalParameter4fARB(GL_VERTEX_PROGRAM_ARB, 3, sy * ct, -st, cy * ct, 0.0f);
        glDrawElements(GL_TRIANGLES, NI, GL_UNSIGNED_SHORT, (const void *)0);
    }
    glDisable(GL_VERTEX_PROGRAM_ARB);
    glDisableClientState(GL_VERTEX_ARRAY);
    glDisableClientState(GL_NORMAL_ARRAY);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glBindBufferARB(GL_ARRAY_BUFFER_ARB, 0);
    glBindBufferARB(GL_ELEMENT_ARRAY_BUFFER_ARB, 0);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_ALPHA_TEST);
    glDisable(GL_TEXTURE_2D);
    ct_frame("t62_0");
    glDeleteProgramsARB(1, &prog);
    glDeleteBuffersARB(2, buf);
    glDeleteTextures(1, &tx);
}
