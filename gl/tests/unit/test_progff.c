/* test_progff.c - the fixed-function vertex program (gl/src/gl/progff.c, D2) against the CPU's own transform
 * (vertex.c's dgl_transform with light.c and texgen.c): random GL states made through GL's entry points, random
 * vertices, each run both ways; the clip position, the colours (front and back), the texture coordinates (over
 * their q, as the CPU divides), the fog distance and the clip planes' distances must agree. Vertices within a hair
 * of a lighting discontinuity (n.L = 0, a spotlight's edge) are left out, and counted.
 *
 * Then the constant table: after random state changes through the entry points, an update re-reads exactly what
 * changed (every value equal to a fresh reading): the setters' generations are complete. And pir's temp renumbering
 * and dead-code removal on random programs: the outputs unchanged. */
#include "unit.h"
#include "../../src/gl/gl_state.h"
#include "../../src/gl/gl_draw.h"
#include "../../src/gl/gl_prog.h"
#include <stdlib.h>
#include <string.h>

#include "ffstate.h"

/* Is the vertex within a hair of a lighting discontinuity (n.L = 0 or a spotlight's edge, for either face)? */
static int near_edge(const dgl_vin *in)
{
    const float *mv = dgl_gl.mv.stack[dgl_gl.mv.depth - 1].m;
    float pe[4], n[3];
    int i, k;
    if (!dgl_gl.lighting)
        return 0;
    for (k = 0; k < 4; k++)
        pe[k] = mv[k] * in->pos[0] + mv[4 + k] * in->pos[1] + mv[8 + k] * in->pos[2] + mv[12 + k] * in->pos[3];
    if (pe[3] != 0 && pe[3] != 1)
        for (k = 0; k < 3; k++)
            pe[k] /= pe[3];
    dgl_eye_normal(in->nrm, n);
    for (i = 0; i < 8; i++) {
        const dgl_light *l = &dgl_gl.light[i];
        float L[3], d, ndl;
        if (!l->enabled)
            continue;
        for (k = 0; k < 3; k++)
            L[k] = l->position[3] == 0 ? l->position[k] : l->position[k] / l->position[3] - pe[k];
        d = sqrtf(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]);
        ndl = (n[0] * L[0] + n[1] * L[1] + n[2] * L[2]) / d;
        if (fabsf(ndl) < 2e-3f)
            return 1;
        if (l->spot_cutoff != 180.0f) {
            const float sd = sqrtf(l->spot_dir[0] * l->spot_dir[0] + l->spot_dir[1] * l->spot_dir[1] +
                                   l->spot_dir[2] * l->spot_dir[2]);
            const float cs = -(L[0] * l->spot_dir[0] + L[1] * l->spot_dir[1] + L[2] * l->spot_dir[2]) / d / sd;
            if (fabsf(cs - cosf(l->spot_cutoff * 3.14159265358979f / 180.0f)) < 2e-3f)
                return 1;
        }
    }
    return 0;
}

static int close(float got, float want, float tol)
{
    return fabsf(got - want) <= tol * (1.0f + fabsf(want));
}

static int checked, skipped, programs, off_checked;

static void one_state(void)
{
    dgl_ffv_key k;
    static pir_prog p;
    static dgl_ptable t;
    int lo, hi, n, i, u;
    rand_state();
    dgl_ffv_key_make(&k);
    CHECK(dgl_ffv_build(&k, &p, &t) == 0);
    dgl_ptable_update(&t, &lo, &hi);
    programs++;
    for (n = 0; n < 24; n++) {
        dgl_vin in;
        dgl_cvtx o;
        float inputs[PIR_VI_COUNT][4], out[PIR_VO_COUNT][4], cq[6][4];
        pir_env e;
        int ok = 1;
        unsigned planes;
        memset(&in, 0, sizeof in);
        memset(inputs, 0, sizeof inputs);
        memset(out, 0, sizeof out);
        in.pos[0] = rr(-2, 2), in.pos[1] = rr(-2, 2), in.pos[2] = rr(-2, 2), in.pos[3] = ri(4) ? 1.0f : rr(0.5f, 2);
        in.nrm[0] = rr(-1, 1), in.nrm[1] = rr(-1, 1), in.nrm[2] = rr(0.2f, 1);
        rand_colour(in.col);
        in.tex[0] = rr(-1, 1), in.tex[1] = rr(-1, 1), in.tex1[0] = rr(-1, 1), in.tex1[1] = rr(-1, 1);
        in.texr[0] = rr(-1, 1), in.texr[1] = rr(-1, 1);
        if (near_edge(&in)) {
            skipped++;
            continue;
        }
        memset(&o, 0, sizeof o);
        if (dgl_gl.color_material)      /* (vertex.c's glColor: the tracked material follows the colour) */
            memcpy(dgl_gl.cur_color, in.col, sizeof in.col), dgl_color_material_apply();
        dgl_transform(&in, &o);
        if (dgl_gl.color_material)      /* (the program's constants after that glColor, as a draw would have them) */
            dgl_ptable_update(&t, &lo, &hi);
        memcpy(inputs[PIR_VI_POS], in.pos, sizeof in.pos);
        memcpy(inputs[PIR_VI_NORMAL], in.nrm, sizeof in.nrm);
        memcpy(inputs[PIR_VI_COL0], in.col, sizeof in.col);
        inputs[PIR_VI_TEX0][0] = in.tex[0], inputs[PIR_VI_TEX0][1] = in.tex[1], inputs[PIR_VI_TEX0][2] = in.texr[0];
        inputs[PIR_VI_TEX0 + 1][0] = in.tex1[0], inputs[PIR_VI_TEX0 + 1][1] = in.tex1[1];
        inputs[PIR_VI_TEX0 + 1][2] = in.texr[1];
        inputs[PIR_VI_TEX0][3] = inputs[PIR_VI_TEX0 + 1][3] = 1;
        memset(&e, 0, sizeof e);
        e.in = (const float (*)[4])inputs, e.out = out, e.k = (const float (*)[4])t.v;
        CHECK(pir_run(&p, &e) == 0);
        ok &= close(out[PIR_VO_HPOS][0], o.x, 1e-5f) && close(out[PIR_VO_HPOS][1], o.y, 1e-5f) &&
              close(out[PIR_VO_HPOS][2], o.z, 1e-5f) && close(out[PIR_VO_HPOS][3], o.w, 1e-5f);
        ok &= close(out[PIR_VO_COL0][0], o.r, 2e-4f) && close(out[PIR_VO_COL0][1], o.g, 2e-4f) &&
              close(out[PIR_VO_COL0][2], o.b, 2e-4f) && close(out[PIR_VO_COL0][3], o.a, 2e-4f);
        if (dgl_gl.lighting && dgl_gl.light_two_side)
            ok &= close(out[PIR_VO_BCOL0][0], o.br, 2e-4f) && close(out[PIR_VO_BCOL0][1], o.bg, 2e-4f) &&
                  close(out[PIR_VO_BCOL0][2], o.bb, 2e-4f) && close(out[PIR_VO_BCOL0][3], o.ba, 2e-4f);
        for (u = 0; u < 2; u++) {
            const float *tc = out[PIR_VO_TEX0 + u], q = tc[3] != 0 ? tc[3] : 1.0f;
            ok &= close(tc[0] / q, u ? o.s1 : o.s, 2e-4f) && close(tc[1] / q, u ? o.t1 : o.t, 2e-4f);
            if (dgl_gl.texr_used || dgl_gl.texgen_on[u])
                ok &= close(tc[2] / q, u ? o.tr1 : o.tr, 2e-4f);
        }
        if (dgl_gl.fog)
            ok &= close(out[PIR_VO_FOGC][0], o.eye_d, 1e-5f);
        planes = dgl_clip_user_planes(cq);
        for (i = 0; i < 6; i++)
            if (planes >> i & 1u) {     /* (the CPU's: in clip coordinates, the same distance) */
                const float d = cq[i][0] * o.x + cq[i][1] * o.y + cq[i][2] * o.z + cq[i][3] * o.w;
                ok &= close(out[PIR_VO_CLIP0 + i][0], d, 2e-3f);
            }
        if (dgl_gl.texgen_on[0] | dgl_gl.texgen_on[1]) {
            /* Unit 1 drawing nothing (no fragment program either): its coordinates as given, unit 0's the same */
            dgl_cvtx o1;
            memset(&o1, 0, sizeof o1);
            dgl_gl.texture_2d1 = 0;
            dgl_transform(&in, &o1);
            dgl_gl.texture_2d1 = 1;
            ok &= o1.s == o.s && o1.t == o.t && o1.tr == o.tr && o1.q == o.q && o1.x == o.x && o1.w == o.w;
            ok &= o1.s1 == in.tex1[0] && o1.t1 == in.tex1[1] && o1.q1 == 1.0f &&
                  o1.tr1 == (dgl_gl.texr_used ? in.texr[1] : 0.0f);
            off_checked++;
        }
        checked++;
        if (!ok) {
            unit_failures++;
            fprintf(stderr, "state %d vertex %d: lighting %d (%d lights) two-side %d cm %d texgen %x/%x fog %d clip %x\n"
                    "  pos %g %g %g %g / %g %g %g %g  col %g %g %g %g / %g %g %g %g\n"
                    "  tex0 %g %g %g / %g %g %g  tex1 %g %g / %g %g  fog %g / %g\n",
                    programs, n, k.lighting, k.nlights, k.two_side, k.cm_mode, k.texgen_on[0], k.texgen_on[1], k.fog,
                    k.clip, out[0][0], out[0][1], out[0][2], out[0][3], o.x, o.y, o.z, o.w, out[1][0], out[1][1],
                    out[1][2], out[1][3], o.r, o.g, o.b, o.a, out[PIR_VO_TEX0][0] / out[PIR_VO_TEX0][3],
                    out[PIR_VO_TEX0][1] / out[PIR_VO_TEX0][3], out[PIR_VO_TEX0][2] / out[PIR_VO_TEX0][3], o.s, o.t,
                    o.tr, out[PIR_VO_TEX0 + 1][0] / out[PIR_VO_TEX0 + 1][3],
                    out[PIR_VO_TEX0 + 1][1] / out[PIR_VO_TEX0 + 1][3], o.s1, o.t1, out[PIR_VO_FOGC][0], o.eye_d);
            return;
        }
    }
}

/* ---- The constant table's generations ------------------------------------------------------------------------- */

static void test_table(void)
{
    dgl_ffv_key k;
    static pir_prog p;
    static dgl_ptable t;
    int round, lo, hi, i, bad = 0;
    rng = 777u;
    rand_state();
    glEnable(GL_LIGHTING);
    glEnable(GL_LIGHT1), glEnable(GL_LIGHT5);
    glEnable(GL_FOG);
    glEnable(GL_CLIP_PLANE2);
    glEnable(GL_TEXTURE_GEN_S);
    glTexGeni(GL_S, GL_TEXTURE_GEN_MODE, GL_EYE_LINEAR);
    glMatrixMode(GL_TEXTURE), glTranslatef(0.5f, 0, 0), glMatrixMode(GL_MODELVIEW);
    dgl_ffv_key_make(&k);
    CHECK(dgl_ffv_build(&k, &p, &t) == 0);
    dgl_ptable_update(&t, &lo, &hi);
    for (round = 0; round < 400; round++) {
        float v[4] = { rnd(), rnd(), rnd(), rnd() };
        GLdouble eq[4] = { v[0], v[1], v[2], v[3] };
        switch (ri(9)) {
        case 0: glTranslatef(v[0], v[1], v[2]); break;
        case 1: glMatrixMode(GL_PROJECTION), glScalef(1 + v[0], 1, 1), glMatrixMode(GL_MODELVIEW); break;
        case 2: glMatrixMode(GL_TEXTURE), glRotatef(v[0] * 90, 0, 0, 1), glMatrixMode(GL_MODELVIEW); break;
        case 3: glLightfv(GL_LIGHT1, ri(2) ? GL_DIFFUSE : GL_POSITION, v); break;
        case 4: glMaterialfv(GL_FRONT_AND_BACK, ri(2) ? GL_SPECULAR : GL_AMBIENT, v); break;
        case 5: glLightModelfv(GL_LIGHT_MODEL_AMBIENT, v); break;
        case 6: glTexGenfv(GL_S, GL_EYE_PLANE, v); break;
        case 7: glClipPlane(GL_CLIP_PLANE2, eq); break;
        default: glPushMatrix(), glRotatef(v[1] * 180, 1, 0, 0), ri(2) ? glPopMatrix() : (void)0; break;
        }
        dgl_ptable_update(&t, &lo, &hi);
        for (i = 0; i < t.n; i++) {
            float w[4];
            if (!dgl_pconst_groups(&t.src[i]))
                continue;
            dgl_pconst_eval(&t.src[i], w);
            if (memcmp(w, t.v[i], sizeof w))
                bad++;
        }
    }
    CHECK(bad == 0);
}

/* ---- pir's temps and dead code -------------------------------------------------------------------------------- */

static void test_alloc(void)
{
    static const int opsx[] = { PIR_ADD, PIR_MUL, PIR_MAD, PIR_DP3, PIR_DP4, PIR_MAX, PIR_MIN, PIR_SGE, PIR_SLT,
                                PIR_RCP, PIR_RSQ, PIR_MOV, PIR_ABS, PIR_FRC, PIR_DPH, PIR_DST, PIR_XPD, PIR_EX2 };
    static pir_prog a, b;
    float in[PIR_VI_COUNT][4], k[8][4], oa[PIR_VO_COUNT][4], ob[PIR_VO_COUNT][4];
    int prog, i, c, bad = 0;
    rng = 4242u;
    for (i = 0; i < PIR_VI_COUNT; i++)
        for (c = 0; c < 4; c++)
            in[i][c] = rr(0.25f, 2);
    for (i = 0; i < 8; i++)
        for (c = 0; c < 4; c++)
            k[i][c] = rr(0.25f, 2);
    for (prog = 0; prog < 300; prog++) {
        const int ntemp = 2 + ri(14), nins = 4 + ri(40);
        int defined[16] = { 0 }, ndef = 0;
        pir_env e;
        pir_init(&a, PIR_VERTEX);
        /* (a temp is read only once written whole: reading one before is undefined, and renumbered differently) */
        for (i = 0; i < nins; i++) {
            pir_src s[3];
            int j, dt = ri(ntemp);
            for (j = 0; j < 3; j++) {
                int f = ri(3);
                if (f == 0 && !ndef)
                    f = 1;
                if (f == 0) {
                    int pick = ri(ndef), t2;
                    for (t2 = 0; t2 < ntemp; t2++)
                        if (defined[t2] && !pick--)
                            break;
                    s[j] = pir_s(PIR_TEMP, t2);
                } else
                    s[j] = pir_s(f == 1 ? PIR_INPUT : PIR_CONST, ri(8));
                s[j] = pir_sw(s[j], ri(4), ri(4), ri(4), ri(4));
                if (ri(4) == 0)
                    s[j] = pir_neg(s[j]);
            }
            if (i >= nins - 4)
                pir_emit(&a, opsx[ri((int)(sizeof opsx / sizeof opsx[0]))], pir_d(PIR_OUTPUT, ri(6), 1u + (unsigned)ri(15)),
                         s[0], s[1], s[2]);
            else {
                const unsigned m = defined[dt] ? 1u + (unsigned)ri(15) : 15u;
                pir_emit(&a, opsx[ri((int)(sizeof opsx / sizeof opsx[0]))], pir_d(PIR_TEMP, dt, m), s[0], s[1], s[2]);
                if (!defined[dt])
                    defined[dt] = 1, ndef++;
            }
        }
        b = a;
        pir_dead_code(&b);
        pir_alloc_temps(&b);
        CHECK(b.ntemps <= a.ntemps);
        for (i = 0; i < PIR_VO_COUNT; i++)
            for (c = 0; c < 4; c++)
                oa[i][c] = ob[i][c] = -7;
        memset(&e, 0, sizeof e);
        e.in = (const float (*)[4])in, e.k = (const float (*)[4])k;
        e.out = oa, pir_run(&a, &e);
        e.out = ob, pir_run(&b, &e);
        for (i = 0; i < PIR_VO_COUNT; i++)
            for (c = 0; c < 4; c++)
                if (memcmp(&oa[i][c], &ob[i][c], sizeof(float)) && !(oa[i][c] != oa[i][c] && ob[i][c] != ob[i][c]))
                    bad++;
    }
    CHECK(bad == 0);
}

void unit_run(void)
{
    int s;
    for (s = 0; s < 400; s++)
        one_state();
    fprintf(stderr, "%d states, %d vertices checked, %d near an edge left out\n", programs, checked, skipped);
    CHECK(checked > 6000);
    CHECK(off_checked > 1000);          /* (vertex.c's unit 1 off under texture generation) */
    CHECK(skipped * 20 < checked);
    test_table();
    test_alloc();
}
