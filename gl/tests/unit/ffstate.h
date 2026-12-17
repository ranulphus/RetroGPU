/* ffstate.h - random GL fixed-function states made through GL's entry points, for the tests of programs made from
 * them (test_progff.c, test_nv40vp.c): lights of every kind, materials, colour material, texgen in every mode,
 * texture matrices with a little perspective, fog, clip planes. */
#ifndef FFSTATE_H
#define FFSTATE_H
#include "../../src/gl/gl_state.h"
#include <math.h>

static unsigned rng = 12345u;
static float rnd(void) { rng = rng * 1103515245u + 12345u; return (float)((rng >> 8) & 0xFFFFu) / 65535.0f; }
static float rr(float a, float b) { return a + (b - a) * rnd(); }
static int ri(int n) { return (int)(rnd() * (float)n * 0.99999f); }

static void rand_matrix(int persp)
{
    glLoadIdentity();
    if (persp) {
        glFrustum(rr(-1.2f, -0.5f), rr(0.5f, 1.2f), rr(-1, -0.4f), rr(0.4f, 1), rr(0.5f, 2), rr(20, 100));
        return;
    }
    glTranslatef(rr(-3, 3), rr(-3, 3), rr(-8, -2));
    glRotatef(rr(0, 360), rr(-1, 1), rr(-1, 1), rr(0.2f, 1));
    glScalef(rr(0.5f, 2), rr(0.5f, 2), rr(0.5f, 2));
}

static void rand_colour(float c[4]) { c[0] = rnd(), c[1] = rnd(), c[2] = rnd(), c[3] = rnd(); }

static void rand_state(void)
{
    int i, u, c, f;
    float v[4];
    dgl_gl_reset();
    glMatrixMode(GL_PROJECTION);
    rand_matrix(1);
    glMatrixMode(GL_MODELVIEW);
    rand_matrix(0);
    dgl_gl.nrm_used = 1;
    if (ri(4))
        glEnable(GL_LIGHTING);
    for (i = 0; i < 8; i++) {
        if (ri(3))
            continue;
        glEnable(GL_LIGHT0 + i);
        rand_colour(v); glLightfv(GL_LIGHT0 + i, GL_AMBIENT, v);
        rand_colour(v); glLightfv(GL_LIGHT0 + i, GL_DIFFUSE, v);
        rand_colour(v); glLightfv(GL_LIGHT0 + i, GL_SPECULAR, v);
        v[0] = rr(-4, 4), v[1] = rr(-4, 4), v[2] = rr(-4, 4), v[3] = ri(3) == 0 ? 0.0f : ri(2) ? 1.0f : rr(0.5f, 2);
        glLightfv(GL_LIGHT0 + i, GL_POSITION, v);
        if (ri(2)) {
            v[0] = rr(-1, 1), v[1] = rr(-1, 1), v[2] = rr(-1, 1);
            glLightfv(GL_LIGHT0 + i, GL_SPOT_DIRECTION, v);
            glLightf(GL_LIGHT0 + i, GL_SPOT_CUTOFF, rr(20, 85));
            glLightf(GL_LIGHT0 + i, GL_SPOT_EXPONENT, ri(3) ? rr(0, 40) : 0.0f);
        }
        if (ri(2)) {
            glLightf(GL_LIGHT0 + i, GL_CONSTANT_ATTENUATION, rr(0.5f, 2));
            glLightf(GL_LIGHT0 + i, GL_LINEAR_ATTENUATION, rr(0, 0.5f));
            glLightf(GL_LIGHT0 + i, GL_QUADRATIC_ATTENUATION, rr(0, 0.2f));
        }
    }
    for (f = 0; f < 2; f++) {
        const GLenum face = f ? GL_BACK : GL_FRONT;
        rand_colour(v); glMaterialfv(face, GL_AMBIENT, v);
        rand_colour(v); glMaterialfv(face, GL_DIFFUSE, v);
        rand_colour(v); glMaterialfv(face, GL_SPECULAR, v);
        rand_colour(v); v[0] *= 0.3f, v[1] *= 0.3f, v[2] *= 0.3f; glMaterialfv(face, GL_EMISSION, v);
        glMaterialf(face, GL_SHININESS, ri(3) ? rr(1, 100) : 0.0f);
    }
    rand_colour(v); v[0] *= 0.3f, v[1] *= 0.3f, v[2] *= 0.3f;
    glLightModelfv(GL_LIGHT_MODEL_AMBIENT, v);
    glLightModeli(GL_LIGHT_MODEL_TWO_SIDE, ri(2));
    glLightModeli(GL_LIGHT_MODEL_LOCAL_VIEWER, ri(2));
    if (ri(2))
        glEnable(GL_NORMALIZE);
    if (ri(2)) {
        static const GLenum modes[5] = { GL_AMBIENT, GL_DIFFUSE, GL_AMBIENT_AND_DIFFUSE, GL_SPECULAR, GL_EMISSION };
        static const GLenum faces[3] = { GL_FRONT, GL_BACK, GL_FRONT_AND_BACK };
        glColorMaterial(faces[ri(3)], modes[ri(5)]);
        glEnable(GL_COLOR_MATERIAL);
    }
    for (u = 0; u < 2; u++) {
        dgl_gl.active_unit = u;
        if (ri(2)) {
            glMatrixMode(GL_TEXTURE);
            glLoadIdentity();
            glTranslatef(rr(-1, 1), rr(-1, 1), rr(-1, 1));
            glRotatef(rr(0, 90), rr(-1, 1), rr(-1, 1), 1);
            if (ri(2)) {                /* (a little perspective: q within 0.5 .. 2) */
                float m[16] = { 1, 0, 0, rr(-0.1f, 0.1f), 0, 1, 0, rr(-0.1f, 0.1f), 0, 0, 1, 0, 0, 0, 0, rr(0.8f, 1.2f) };
                glMultMatrixf(m);
            }
            glMatrixMode(GL_MODELVIEW);
        }
        for (c = 0; c < 4; c++) {
            static const GLenum coords[4] = { GL_S, GL_T, GL_R, GL_Q };
            GLenum m;
            if (ri(3))
                continue;
            switch (ri(5)) {
            case 0: m = GL_OBJECT_LINEAR; break;
            case 1: m = GL_EYE_LINEAR; break;
            case 2: m = c < 2 ? GL_SPHERE_MAP : GL_EYE_LINEAR; break;
            case 3: m = c < 3 ? GL_NORMAL_MAP_ARB : GL_OBJECT_LINEAR; break;
            default: m = c < 3 ? GL_REFLECTION_MAP_ARB : GL_EYE_LINEAR; break;
            }
            glTexGeni(coords[c], GL_TEXTURE_GEN_MODE, (GLint)m);
            v[0] = rr(-1, 1), v[1] = rr(-1, 1), v[2] = rr(-1, 1), v[3] = rr(-1, 1);
            glTexGenfv(coords[c], GL_OBJECT_PLANE, v);
            v[0] = rr(-1, 1), v[1] = rr(-1, 1), v[2] = rr(-1, 1), v[3] = rr(-1, 1);
            glTexGenfv(coords[c], GL_EYE_PLANE, v);
            if (c == 3)                 /* (q generated: kept within 0.5 .. 2 by its plane) */
                v[0] = v[1] = v[2] = 0, v[3] = rr(0.5f, 2), glTexGenfv(coords[c], GL_OBJECT_PLANE, v),
                glTexGenfv(coords[c], GL_EYE_PLANE, v);
            glEnable(GL_TEXTURE_GEN_S + c);
        }
    }
    dgl_gl.active_unit = 0;
    dgl_gl.texture_2d1 = 1;             /* (unit 1 drawing: vertex.c generates a unit's coordinates only then, or for a
                                         * fragment program; test_progff checks the other way apart) */
    dgl_gl.texr_used = ri(2);
    if (ri(2))
        glEnable(GL_FOG);
    for (i = 0; i < 6; i++)
        if (!ri(3)) {
            GLdouble eq[4] = { rr(-1, 1), rr(-1, 1), rr(-1, 1), rr(-2, 2) };
            glClipPlane(GL_CLIP_PLANE0 + i, eq);
            glEnable(GL_CLIP_PLANE0 + i);
        }
}

#endif
