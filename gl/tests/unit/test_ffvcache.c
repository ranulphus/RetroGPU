/* test_ffvcache.c - the fixed function's program caches under Fifth Wheel's frames with shadow maps: progff.c's
 * generator cache (dgl_ffv_current) as it is, and the NV30 and R300 back ends' tables of programs compiled on the card
 * as a model of their code (tnl_draw's: DGL_TNL_PROGRAMS entries taken in turn, keyed by the generator's serial and
 * the draw's sets, nunits | unit_src[0] << 2 | unit_src[1] << 3 | fogging << 4; each program the back end's remap of
 * the generator's, compiled by the family's own compiler, at slots from 16 up to the family's room, every entry
 * freed when a program doesn't fit). The compilers are the real nv40vp.c and r500vs.c, so the slots are the cards'.
 *
 * The frames are Fifth Wheel's (~/FifthWheel 1ec6fdb, FW3H's highlights at HIGH with high.shadows = 2, and at ULTRA),
 * as its headless build drew them on 2026-12-19 under a shim that logged, at every triangle draw, the GL state
 * dgl_ffv_key_make reads and the back ends' sets (gl/docs/dx9.md, "The fixed function's program caches"): the
 * keys run W P G P G .. R L LG L LG .. P T P T, a frame's draws in runs of one state. Replayed through 4 entries and
 * 8 that log gave 22,418 programs made and 26,243 compiled over FW3H's 4,776 frames; the 7600 GT measured 20,966 and
 * 25,555 (p4cuda b32, DGL-TNLSTAT), the X1650 Pro 22,076 and 26,257; without the maps 557 and 696, both cards 557.
 * With 4 and 8 here: 6, 7 and 9 programs made a frame (HIGH, HIGH fogged, ULTRA), 7 to 13 compiled.
 *
 * Checked: once each state has been seen, the generator makes nothing in any frame; the NV40's and the R500's tables
 * (the 7600 GT's, the X1650's) compile nothing, every frame's programs together well inside their slots; the NV30's
 * and the R300 family's (240 slots) compile nothing where a kind's programs fit (HIGH, HIGH fogged) and are said for
 * ULTRA, whose 10 don't (319 and 255 instructions: refilled each frame, a limit of the slots, not of the caches). A
 * key's program keeps its serial while it is cached and gets a new one when made again; 16 keys in turn stay cached,
 * 17 are made again each time (least recently used); a table's constants read again when its groups moved while
 * another program was current. */
#include "unit.h"
#include "../../src/gl/gl_state.h"
#include "../../src/gl/gl_prog.h"
#include "../../src/backend/backend.h"
#include "../../src/dgl/dgl.h"
#include "nvidia/nv40vp.h"
#include "radeon/r500vs.h"
#include <string.h>

/* ext.c's units (glActiveTextureARB) from a back end of two units */
static void caps(dgl_caps *c) { c->texture_units = 2; }
static dgl_backend be = { .name = "test", .caps = caps };
const dgl_backend *dgl_be = &be;
const rg_device *dgl_dev;

/* lists.c's calls into progdraw.c, which this test doesn't link (test_lists.c's stand-ins) */
void *dgl_prog_snapshot_imm(int count) { (void)count; return NULL; }
void *dgl_prog_snapshot_arrays(GLint lo, GLint hi) { (void)lo, (void)hi; return NULL; }
void dgl_prog_imm_use(const void *snap, int n) { (void)snap, (void)n; }
void dgl_prog_imm_done(void) {}

/* ---- Fifth Wheel's states (the log's keys and sets) ------------------------------------------------------------ */

enum {
    S_W,        /* the world: unit 0's texture matrix, unit 1's S and T object-linear (the grain), both units */
    S_P,        /* plain, untextured (the depth pass's casters, the HUD's flat parts) */
    S_G,        /* glossy: unit 0's S and T by sphere map (the depth pass's casters) */
    S_R,        /* the map's receivers: unit 0's S, T, R and Q eye-linear through its texture matrix; fog off */
    S_L,        /* lit: light 0 directional, colour material (ambient and diffuse, both faces), untextured */
    S_LG,       /* lit and glossy */
    S_T,        /* plain, textured (the sky, the HUD, life) */
    S_N
};

typedef struct { int state, fog; } fw_draw;

static int cur_nunits, cur_src[2], cur_fog;

static void set_state(int s, int fog)
{
    static const float ps[4] = { 1, 0, 0, 0 }, pt[4] = { 0, 1, 0, 0 }, pr[4] = { 0, 0, 1, 0 }, pq[4] = { 0, 0, 0, 1 };
    const int lit = s == S_L || s == S_LG, sphere = s == S_G || s == S_LG;
    int u;
    if (s == S_R)
        fog = 0;                        /* (shadowmap_apply turns it off) */
    (lit ? glEnable : glDisable)(GL_LIGHTING);
    (lit ? glEnable : glDisable)(GL_COLOR_MATERIAL);
    (fog ? glEnable : glDisable)(GL_FOG);
    for (u = 0; u < 2; u++) {
        glActiveTextureARB(GL_TEXTURE0_ARB + u);
        glMatrixMode(GL_TEXTURE);
        glLoadIdentity();
        if (u == 0 && (s == S_W || s == S_R))
            glTranslatef(0.5f, 0.5f, 0.5f), glScalef(0.5f, 0.25f, 0.5f);
        glMatrixMode(GL_MODELVIEW);
        glDisable(GL_TEXTURE_GEN_S), glDisable(GL_TEXTURE_GEN_T), glDisable(GL_TEXTURE_GEN_R);
        glDisable(GL_TEXTURE_GEN_Q);
        if (u == 0 && sphere) {
            glTexGeni(GL_S, GL_TEXTURE_GEN_MODE, GL_SPHERE_MAP), glTexGeni(GL_T, GL_TEXTURE_GEN_MODE, GL_SPHERE_MAP);
            glEnable(GL_TEXTURE_GEN_S), glEnable(GL_TEXTURE_GEN_T);
        } else if (u == 0 && s == S_R) {
            glTexGeni(GL_S, GL_TEXTURE_GEN_MODE, GL_EYE_LINEAR), glTexGeni(GL_T, GL_TEXTURE_GEN_MODE, GL_EYE_LINEAR);
            glTexGeni(GL_R, GL_TEXTURE_GEN_MODE, GL_EYE_LINEAR), glTexGeni(GL_Q, GL_TEXTURE_GEN_MODE, GL_EYE_LINEAR);
            glTexGenfv(GL_S, GL_EYE_PLANE, ps), glTexGenfv(GL_T, GL_EYE_PLANE, pt);
            glTexGenfv(GL_R, GL_EYE_PLANE, pr), glTexGenfv(GL_Q, GL_EYE_PLANE, pq);
            glEnable(GL_TEXTURE_GEN_S), glEnable(GL_TEXTURE_GEN_T), glEnable(GL_TEXTURE_GEN_R);
            glEnable(GL_TEXTURE_GEN_Q);
        } else if (u == 1 && s == S_W) {
            glTexGeni(GL_S, GL_TEXTURE_GEN_MODE, GL_OBJECT_LINEAR);
            glTexGeni(GL_T, GL_TEXTURE_GEN_MODE, GL_OBJECT_LINEAR);
            glEnable(GL_TEXTURE_GEN_S), glEnable(GL_TEXTURE_GEN_T);
        }
    }
    glActiveTextureARB(GL_TEXTURE0_ARB);
    /* the back ends' sets: the units with a texture (the world's both; the untextured states none) */
    cur_nunits = s == S_W ? 2 : s == S_P || s == S_L ? 0 : 1;
    cur_src[0] = 0, cur_src[1] = 1;
    cur_fog = fog;
}

static void base_state(void)
{
    dgl_gl_reset();
    dgl_gl.nrm_used = 1;
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-1, 1, -0.75, 0.75, 2, 400);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glRotatef(20, 1, 0, 0);
    glTranslatef(-30, -12, -40);
    glEnable(GL_LIGHT0);                /* (directional, GL's default: light.c's kind 8, spot exponent 0) */
    glColorMaterial(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE);
    glMaterialf(GL_FRONT_AND_BACK, GL_SHININESS, 24.0f);
    glFogi(GL_FOG_MODE, GL_LINEAR);
}

/* ---- The back ends' tables (nv30/backend.c's and r300/backend.c's tnl_draw) -------------------------------------- */

enum { F_NV40, F_NV30, F_R500, F_R300, F_N };
static const char *const fname[F_N] = { "NV40", "NV30", "R500", "R300/R400" };
static const int room[F_N] = { NV40VP_MAX_INST, NV30VP_MAX_INST, R500VS_MAX_INST, R300VS_MAX_INST };

typedef struct { unsigned serial; int sig, n; } vpc_entry;
typedef struct {
    vpc_entry e[DGL_TNL_PROGRAMS];
    int next, slot_next, compiles, wipes, refused;
} vpc_table;
static vpc_table tab[F_N];

static int sig_now(void)
{
    return cur_nunits | (cur_nunits > 0 ? cur_src[0] << 2 : 0) | (cur_nunits > 1 ? cur_src[1] << 3 : 0) |
           (cur_fog ? 16 : 0);
}

/* The back ends' vp_remap: unit u's coordinates to its stage's set, the fog distance to the set after them, the rest
 * dropped (the R300's keeps only the position and colour besides) */
static void remap(pir_prog *p, const pir_prog *src, int r300)
{
    int i, j = 0, s;
    *p = *src;
    p->outputs = 0;
    for (i = 0; i < src->n; i++) {
        pir_inst in = src->ins[i];
        if (in.d.file == PIR_OUTPUT) {
            const int o = in.d.index;
            if (o >= PIR_VO_TEX0 && o < PIR_VO_TEX0 + 8) {
                int to = -1;
                for (s = 0; s < cur_nunits; s++)
                    if (o == PIR_VO_TEX0 + cur_src[s])
                        to = PIR_VO_TEX0 + s;
                if (to < 0)
                    continue;
                in.d.index = (int16_t)to;
            } else if (o == PIR_VO_FOGC) {
                if (!cur_fog)
                    continue;
                in.d.index = (int16_t)(PIR_VO_TEX0 + cur_nunits);
            } else if (r300 && o != PIR_VO_HPOS && o != PIR_VO_COL0)
                continue;
            p->outputs |= 1u << in.d.index;
        }
        p->ins[j++] = in;
    }
    p->n = j;
    pir_dead_code(p);
}

/* The family's instructions for e's program with the draw's sets (-1: the card can't run it) */
static int compiled_length(int f, const dgl_ffv_entry *e)
{
    static pir_prog p;
    static nv40_vp nv;
    static r500_vs rv;
    int imap[PIR_VI_COUNT], omap[PIR_VO_COUNT], i, k, ni = 0;
    remap(&p, &e->prog, f >= F_R500);
    if (f == F_NV40)
        return nv40_vp_compile(&p, 0, &nv) == 0 ? nv.n : -1;
    if (f == F_NV30)
        return nv30_vp_compile(&p, 0, &nv) == 0 ? nv.n : -1;
    for (i = 0; i < PIR_VI_COUNT; i++)
        imap[i] = -1;
    for (i = 0; i < PIR_VI_COUNT; i++)                  /* (tnl_draw's streams: position, normal, colour, sets 0, 1) */
        if ((i == PIR_VI_POS || i == PIR_VI_NORMAL || i == PIR_VI_COL0 || i == PIR_VI_TEX0 || i == PIR_VI_TEX0 + 1) &&
            (p.inputs >> i & 1u))
            imap[i] = ni++;
    for (i = 0; i < PIR_VO_COUNT; i++)
        omap[i] = -1;
    omap[PIR_VO_HPOS] = 0, omap[PIR_VO_COL0] = 1;
    for (k = 0; k < cur_nunits + cur_fog; k++)
        omap[PIR_VO_TEX0 + k] = 2 + k;
    return r500_vs_compile_family(&p, imap, omap, 0, f == F_R500 ? R500VS_FAMILY_R5XX : R500VS_FAMILY_R3XX, &rv) == 0
           ? rv.n : -1;
}

/* One draw on family f's table, as tnl_draw finds or compiles its program */
static void be_draw(int f, const dgl_ffv_entry *e)
{
    vpc_table *t = &tab[f];
    const int sig = sig_now();
    int i, n;
    for (i = 0; i < DGL_TNL_PROGRAMS; i++)
        if (t->e[i].serial == e->serial && t->e[i].sig == sig)
            return;
    if ((n = compiled_length(f, e)) < 0) {
        t->refused++;
        return;
    }
    if (t->slot_next + n > room[f]) {
        memset(t->e, 0, sizeof t->e);
        t->slot_next = 16;
        t->wipes++;
    }
    t->e[t->next].serial = e->serial, t->e[t->next].sig = sig, t->e[t->next].n = n;
    t->next = (t->next + 1) % DGL_TNL_PROGRAMS;
    t->slot_next += n;
    t->compiles++;
}

static void be_reset(void)
{
    int f;
    memset(tab, 0, sizeof tab);
    for (f = 0; f < F_N; f++)
        tab[f].slot_next = 16;
}

/* ---- The frames ------------------------------------------------------------------------------------------------ */

/* (the log's commonest frame at HIGH: 1,472 of FW3H's 4,776) */
static const fw_draw high[] = {
    { S_W, 0 }, { S_P, 0 }, { S_G, 0 }, { S_P, 0 }, { S_G, 0 }, { S_P, 0 }, { S_G, 0 }, { S_P, 0 }, { S_G, 0 },
    { S_R, 0 }, { S_L, 0 }, { S_LG, 0 }, { S_L, 0 }, { S_LG, 0 }, { S_L, 0 }, { S_LG, 0 }, { S_L, 0 }, { S_LG, 0 },
    { S_P, 0 }, { S_T, 0 }, { S_P, 0 }, { S_T, 0 }, { S_P, 0 }, { S_T, 0 }, { S_P, 0 }, { S_T, 0 },
};
/* (frame 1300 of 138 with the fog on: the receivers' pass and the HUD without it) */
static const fw_draw high_fog[] = {
    { S_W, 1 }, { S_P, 1 }, { S_G, 1 }, { S_P, 1 }, { S_G, 1 }, { S_P, 1 }, { S_G, 1 }, { S_R, 0 },
    { S_L, 1 }, { S_LG, 1 }, { S_L, 1 }, { S_LG, 1 }, { S_L, 1 }, { S_LG, 1 }, { S_L, 1 }, { S_LG, 1 }, { S_L, 1 },
    { S_LG, 1 }, { S_P, 1 }, { S_T, 1 }, { S_P, 0 }, { S_T, 0 }, { S_P, 0 }, { S_T, 0 }, { S_P, 0 }, { S_T, 0 },
};
/* (frame 2000 at ULTRA: the mirror's view with fog first, then the main one) */
static const fw_draw ultra[] = {
    { S_P, 0 }, { S_T, 0 }, { S_W, 1 }, { S_L, 1 }, { S_LG, 1 }, { S_L, 1 }, { S_LG, 1 }, { S_P, 0 }, { S_W, 0 },
    { S_P, 0 }, { S_G, 0 }, { S_P, 0 }, { S_G, 0 }, { S_P, 0 }, { S_G, 0 }, { S_P, 0 }, { S_G, 0 }, { S_P, 0 },
    { S_G, 0 }, { S_R, 0 }, { S_L, 0 }, { S_LG, 0 }, { S_L, 0 }, { S_LG, 0 }, { S_L, 0 }, { S_LG, 0 }, { S_L, 0 },
    { S_LG, 0 }, { S_P, 0 }, { S_T, 0 }, { S_P, 0 }, { S_T, 0 }, { S_P, 0 }, { S_T, 0 },
};
static const struct { const char *name; const fw_draw *d; int n; } kinds[] = {
    { "HIGH", high, (int)(sizeof high / sizeof *high) },
    { "HIGH, fogged", high_fog, (int)(sizeof high_fog / sizeof *high_fog) },
    { "ULTRA", ultra, (int)(sizeof ultra / sizeof *ultra) },
};

/* One frame: each draw's program from the generator, then each family's table; the programs made and compiled */
static void frame(int kind, unsigned long *built, int compiled[F_N])
{
    const unsigned long b0 = dgl_ffv_built;
    int c0[F_N], i, f, lo, hi;
    for (f = 0; f < F_N; f++)
        c0[f] = tab[f].compiles;
    for (i = 0; i < kinds[kind].n; i++) {
        const dgl_ffv_entry *e;
        set_state(kinds[kind].d[i].state, kinds[kind].d[i].fog);
        glTranslatef(0.25f, 0, 0);      /* (each run's own matrices: a vehicle's place) */
        e = dgl_ffv_current(&lo, &hi);
        CHECK(e != NULL);
        if (!e)
            return;
        for (f = 0; f < F_N; f++)
            be_draw(f, e);
    }
    *built = dgl_ffv_built - b0;
    for (f = 0; f < F_N; f++)
        compiled[f] = tab[f].compiles - c0[f];
}

/* The programs a run of frames uses on family f: how many, and their instructions together */
static int ws_n[F_N], ws_len[F_N];
static unsigned ws_serial[F_N][64];
static int ws_sig[F_N][64];
static void ws_note(int f, const dgl_ffv_entry *e)
{
    int i, sig = sig_now();
    for (i = 0; i < ws_n[f]; i++)
        if (ws_serial[f][i] == e->serial && ws_sig[f][i] == sig)
            return;
    if (ws_n[f] < 64) {
        ws_serial[f][ws_n[f]] = e->serial, ws_sig[f][ws_n[f]] = sig, ws_n[f]++;
        ws_len[f] += compiled_length(f, e);
    }
}

static void test_frames(void)
{
    unsigned long built;
    int compiled[F_N], k, f, r, i, lo, hi;
    base_state();
    be_reset();
    /* each kind once: the states first seen */
    for (k = 0; k < 3; k++) {
        frame(k, &built, compiled);
        fprintf(stderr, "first %-12s frame: %lu programs made, compiled NV40 %d NV30 %d R500 %d R300 %d\n",
                kinds[k].name, built, compiled[F_NV40], compiled[F_NV30], compiled[F_R500], compiled[F_R300]);
    }
    /* each kind alone, then FW3H's mix (long runs of HIGH, the fogged stretch, ULTRA's, interleaved): the programs
     * made and compiled a frame */
    for (k = 0; k <= 3; k++) {
        const int frames = k < 3 ? 50 : 200;
        unsigned long b = 0;
        int c[F_N] = { 0 }, w0[F_N], seen = 0;
        memset(ws_n, 0, sizeof ws_n), memset(ws_len, 0, sizeof ws_len);
        if (k < 3)                              /* (from the last kind to this one: its refill, which a wipe of the
                                                 * slots mid-frame takes two frames over) */
            frame(k, &built, compiled), frame(k, &built, compiled);
        for (f = 0; f < F_N; f++)
            w0[f] = tab[f].wipes;
        for (r = 0; r < frames; r++) {
            const int kind = k < 3 ? k : r % 10 < 6 ? 0 : r % 10 < 8 ? 1 : 2;
            frame(kind, &built, compiled);
            b += built;
            for (f = 0; f < F_N; f++)
                c[f] += compiled[f];
            for (i = 0; i < kinds[kind].n && !(seen >> kind & 1); i++) {    /* (the programs the kind's frame uses) */
                set_state(kinds[kind].d[i].state, kinds[kind].d[i].fog);
                for (f = 0; f < F_N; f++)
                    ws_note(f, dgl_ffv_current(&lo, &hi));
            }
            seen |= 1 << kind;
        }
        fprintf(stderr, "%-12s x%d: %.2f programs made a frame; compiled a frame NV40 %.2f NV30 %.2f R500 %.2f R300 %.2f; "
                "its programs' instructions NV40 %d of %d, NV30 %d of %d, R500 %d of %d, R300 %d of %d\n",
                k < 3 ? kinds[k].name : "the mix", frames, (double)b / frames, (double)c[F_NV40] / frames,
                (double)c[F_NV30] / frames, (double)c[F_R500] / frames, (double)c[F_R300] / frames,
                ws_len[F_NV40], room[F_NV40] - 16, ws_len[F_NV30], room[F_NV30] - 16, ws_len[F_R500],
                room[F_R500] - 16, ws_len[F_R300], room[F_R300] - 16);
        CHECK(b == 0);                          /* (the generator: nothing made once every state was seen) */
        for (f = 0; f < F_N; f++) {
            CHECK(tab[f].refused == 0);
            if (ws_len[f] <= room[f] - 16) {    /* (the 7600 GT's and the X1650's everywhere: compiled once only) */
                CHECK(c[f] == 0);
                CHECK(tab[f].wipes == w0[f]);
            } else                              /* (the NV30's and the R300 family's 240 slots: refilled) */
                CHECK(f == F_NV30 || f == F_R300);
        }
        CHECK(ws_len[F_NV40] <= room[F_NV40] - 16 && ws_len[F_R500] <= room[F_R500] - 16);
    }
    for (f = 0; f < F_N; f++)
        fprintf(stderr, "%s: %d wipes of its slots in all\n", fname[f], tab[f].wipes);
}

/* ---- The generator cache's own behaviour --------------------------------------------------------------------- */

/* A state of its own for each i < 32: lights by number and kind (a key apiece) */
static void distinct_state(int i)
{
    int l;
    glEnable(GL_LIGHTING);
    for (l = 0; l < 8; l++)
        (i >> 2 & 7) == l ? glEnable(GL_LIGHT0 + l) : glDisable(GL_LIGHT0 + l);
    (i & 1 ? glEnable : glDisable)(GL_FOG);
    (i & 2 ? glEnable : glDisable)(GL_NORMALIZE);
    (i & 32 ? glEnable : glDisable)(GL_COLOR_MATERIAL);
}

static void test_lru(void)
{
    unsigned serial[17];
    unsigned long b0;
    int i, round, lo, hi;
    const dgl_ffv_entry *e;
    base_state();
    for (i = 0; i < 17; i++) {          /* (17 keys apart: none of them the frames' above) */
        distinct_state(i);
        serial[i] = (e = dgl_ffv_current(&lo, &hi)) ? e->serial : 0;
        CHECK(serial[i] != 0);
    }
    /* 16 of them in turn: all cached once made, their serials kept */
    for (round = 0; round < 3; round++)
        for (i = 1; i < 17; i++) {
            b0 = dgl_ffv_built;
            distinct_state(i);
            e = dgl_ffv_current(&lo, &hi);
            CHECK(e && dgl_ffv_built == b0);
            if (e && round == 2)
                CHECK(e->serial == serial[i]);
        }
    /* key 0 was the least recently used: made again, with a new serial; then key 1 is the oldest */
    b0 = dgl_ffv_built;
    distinct_state(0);
    e = dgl_ffv_current(&lo, &hi);
    CHECK(e && dgl_ffv_built == b0 + 1 && e->serial != serial[0]);
    b0 = dgl_ffv_built;
    distinct_state(1);
    e = dgl_ffv_current(&lo, &hi);
    CHECK(e && dgl_ffv_built == b0 + 1);
    /* 17 in turn: after a first round, each made again every time (the least recently used is always the one wanted
     * next: Fifth Wheel's 7 keys through 4 entries) */
    for (round = 0; round < 3; round++) {
        if (round == 1)
            b0 = dgl_ffv_built;
        for (i = 0; i < 17; i++) {
            distinct_state(i);
            CHECK(dgl_ffv_current(&lo, &hi) != NULL);
        }
    }
    CHECK(dgl_ffv_built - b0 == 34);
}

/* A program's constants after its groups moved while another was current: read again on its return */
static void test_table_return(void)
{
    const dgl_ffv_entry *a, *b;
    int lo, hi, i, bad = 0;
    base_state();
    set_state(S_L, 1);
    a = dgl_ffv_current(&lo, &hi);
    set_state(S_R, 0);
    b = dgl_ffv_current(&lo, &hi);
    CHECK(a && b && a != b);
    glTranslatef(3, 1, -2);             /* (the modelview, the light, the fog: while b is current) */
    {
        static const float pos[4] = { 0.3f, 0.8f, 0.5f, 0 }, col[4] = { 0.9f, 0.2f, 0.1f, 1 };
        glLightfv(GL_LIGHT0, GL_POSITION, pos);
        glLightfv(GL_LIGHT0, GL_DIFFUSE, col);
        glFogf(GL_FOG_END, 123.0f);
    }
    b = dgl_ffv_current(&lo, &hi);
    set_state(S_L, 1);
    a = dgl_ffv_current(&lo, &hi);
    CHECK(a != NULL && lo <= hi);
    for (i = 0; a && i < a->table.n; i++) {
        float v[4];
        if (!dgl_pconst_groups(&a->table.src[i]))
            continue;
        dgl_pconst_eval(&a->table.src[i], v);
        bad += memcmp(v, a->table.v[i], sizeof v) != 0;
    }
    CHECK(bad == 0);
}

void unit_run(void)
{
    test_frames();
    test_lru();
    test_table_return();
}
