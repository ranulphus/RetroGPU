/* test_sis6326tri.c - the SiS 6326 layer's 3D set-up (hal/src/sis6326/tri.c, tex.c) against a model of the chip's
 * register interface as the sources describe it (docs/sis6326.md, SI2): the three vertex slots, TPRIMSET's top,
 * middle and bottom slots and its direction bit, the fire on vertex c's ARGB, TEND after each triangle, and the 3D
 * queue's room (TSTATUS D[27:16]). Checked for every triangle:
 *   - the slots hold the vertices given (plus sis_3d_xy_bias), each register the state needs written;
 *   - top, middle and bottom are a permutation of the slots, in y order;
 *   - the direction bit says which side of the top-bottom edge the middle vertex lies (right to left when on or left
 *     of it, Utah-GLX's rule);
 *   - flat shading names the position vertex c sorted to;
 *   - vertex c's ARGB is the last vertex write, TEND follows it;
 *   - no more writes than the room TSTATUS last gave (the model's room is random, often none);
 * and the state registers (enables, Z, destination, blend, fog, the texture's format, levels, bases and pitch
 * codes) as the calls set them. Then the texture layout against Utah-GLX's pitch formulas and its 32-byte level
 * alignment. This checks the layer against the sources' reading of the chip, not the chip: SISTRI0 and SISTRI do. */
#include "unit.h"
#include "sis6326/sis6326.h"
#include "sis6326/regs_sis6326.h"
#include "mga/sys.h"
#include <math.h>
#include <stdint.h>
#include <stdlib.h>

sis_chip sis;
uint8_t sis_found_sr[64];
static uint8_t regs[0x10000], sr[64], *vram;
static uint32_t now_us, rng = 99;
static long budget;                     /* writes allowed since the last TSTATUS read */
static int drain_model;                 /* 1: TSTATUS as the P3's, 3776 at idle less the writes in flight, the
                                           engine taking a few at each read (queue_limit) */
static long in_flight, most_in_flight;
static int state_sent_busy;             /* a state register written with writes in flight */
static int status_reads, zero_room;
static uint32_t written;                /* bit per (slot * 8 + register) written since the last PRIMSET */
static int fired, tend_after_fire, writes_after_fire, primsets;
static const sis_vertex *want[3];       /* the triangle the test sent */
static int want_flat, want_tex, want_fs, triangles_checked;
static int skip_fire_checks;            /* (sis_3d_clear's own triangles: checked by clear_3d) */

/* (recover.c's: a stuck busy bit (82AB D6), cleared by a command with these bits, or never: -1; 8284 D31 set) */
static int busy_stuck, ece_stuck;
static int ece_clear_bits = -1;
static uint32_t clock_reads, clock_jump;     /* (the waits' clock: reads counted; a jump forward on the next read) */
uint32_t sys_time_us(void) { clock_reads++; now_us += 7 + clock_jump; clock_jump = 0; return now_us; }
uint8_t sis_sr_read(uint8_t i) { return sr[i & 63]; }
void sis_sr_write(uint8_t i, uint8_t v) { sr[i & 63] = v; }

static uint32_t rnd(uint32_t n)
{
    rng = rng * 1103515245u + 12345u;
    return n ? (rng >> 8) % n : 0;
}

static uint32_t r32(uint32_t off) { uint32_t v; memcpy(&v, regs + off, 4); return v; }
static float fl(uint32_t off) { float f; memcpy(&f, regs + off, 4); return f; }

uint32_t sis_rd32(uint32_t off)
{
    if (off == SIS_3D_STATUS && drain_model) {
        in_flight -= (long)rnd(41);
        if (in_flight < 0)
            in_flight = 0;
        status_reads++;
        budget = 3776 - in_flight;
        return (uint32_t)budget << 16 | (in_flight ? 0u : SIS_3D_STATUS_IDLEQE | SIS_3D_STATUS_IDLE);
    }
    if (off == SIS_3D_STATUS) {
        /* room: often none, else up to 64 entries; the engine always idle */
        uint32_t free = rnd(4) == 0 ? 0 : rnd(65);
        if ((long)free < budget)            /* (the room never shrinks without writes: the engine only drains) */
            free = (uint32_t)budget;
        status_reads++;
        zero_room += free == 0;
        budget = (long)free;
        return free << 16 | SIS_3D_STATUS_IDLEQE | SIS_3D_STATUS_IDLE;
    }
    if (off == SIS_2D_DST && ece_stuck)
        return r32(off) | SIS_2D_ECE_BUSY;
    return r32(off);
}

uint16_t sis_rd16(uint32_t off)
{
    if (off == SIS_2D_CMD)
        return (uint16_t)(SIS_CMD_QEMPTY | (busy_stuck ? SIS_CMD_BUSY : 0u));
    return (uint16_t)r32(off);
}
void sys_delay_us(uint32_t us) { now_us += us; }

static void check_fire(void)
{
    const uint32_t prim = r32(SIS_3D_PRIMSET);
    const int top = (int)(prim >> 16) & 3, mid = (int)(prim >> 14) & 3, bot = (int)(prim >> 12) & 3;
    const int dir = (prim & SIS_PRIM_DIR_RL) != 0, shade = (int)(prim >> 18) & 7;
    int i, k;
    triangles_checked++;
    if (skip_fire_checks)
        return;
    CHECK_EQ(prim & 7u, SIS_PRIM_TRI);
    CHECK_EQ(prim & 0xF00u, SIS_PRIM_FIRE_ARGBC);
    CHECK(top < 3 && mid < 3 && bot < 3 && top != mid && mid != bot && top != bot);
    if (!(top < 3 && mid < 3 && bot < 3))
        return;
    for (i = 0; i < 3; i++) {
        const uint32_t vb = SIS_3D_VERTEX(i);
        static const uint32_t need[] = { SIS_3D_V_Z, SIS_3D_V_X, SIS_3D_V_Y, SIS_3D_V_ARGB };
        for (k = 0; k < 4; k++)
            CHECK(written & (1u << (i * 8 + need[k] / 4)));
        if (want_tex)
            CHECK((written >> (i * 8 + 5) & 7u) == 7u);
        if (want_fs)
            CHECK(written & (1u << (i * 8)));
        CHECK(fl(vb + SIS_3D_V_X) == want[i]->x + sis_3d_xy_bias);
        CHECK(fl(vb + SIS_3D_V_Y) == want[i]->y + sis_3d_xy_bias);
        CHECK(fl(vb + SIS_3D_V_Z) == (want[i]->z > SIS_3D_Z_MAX ? SIS_3D_Z_MAX : want[i]->z));
        if (!sis_3d_span_fix)               /* (with the centring the colours move: span_fix checks them) */
            CHECK_EQ(r32(vb + SIS_3D_V_ARGB), want[i]->argb);
    }
    {
        const double yt = fl(SIS_3D_VERTEX(top) + SIS_3D_V_Y), ym = fl(SIS_3D_VERTEX(mid) + SIS_3D_V_Y),
                     yb = fl(SIS_3D_VERTEX(bot) + SIS_3D_V_Y);
        const double xt = fl(SIS_3D_VERTEX(top) + SIS_3D_V_X), xm = fl(SIS_3D_VERTEX(mid) + SIS_3D_V_X),
                     xb = fl(SIS_3D_VERTEX(bot) + SIS_3D_V_X);
        double side;
        CHECK(yt <= ym && ym <= yb);
        /* the middle against the top-bottom edge at its y (> 0: right of it) */
        side = xm - (xb + (ym - yb) * (xt - xb) / (yt - yb));
        if (fabs(side) > 1e-3)
            CHECK_EQ(dir, side > 0 ? 0 : 1);
    }
    if (want_flat) {
        const int pos = top == 2 ? 1 : mid == 2 ? 2 : 3;
        CHECK_EQ(shade, pos);
    } else
        CHECK_EQ(shade, 4);
}

void sis_wr32(uint32_t off, uint32_t v)
{
    if (off >= 0x8800u) {
        budget--;
        CHECK(budget >= 0);
        if (drain_model && off == SIS_3D_ZSET && in_flight)
            state_sent_busy = 1;
        if (++in_flight > most_in_flight)
            most_in_flight = in_flight;
    }
    memcpy(regs + off, &v, 4);
    if (off == SIS_3D_PRIMSET) {
        CHECK(primsets == 0 || tend_after_fire);
        primsets++;
        written = 0, fired = 0, tend_after_fire = 0, writes_after_fire = 0;
    } else if (off >= SIS_3D_VERTEX(0) && off < SIS_3D_VERTEX(3)) {
        const uint32_t rel = off - SIS_3D_VERTEX(0);
        writes_after_fire += fired;
        written |= 1u << ((rel / 0x20u) * 8 + (rel % 0x20u) / 4);
        if (off == SIS_3D_VERTEX(2) + SIS_3D_V_ARGB) {
            fired = 1;
            check_fire();
        }
    }
}

void sis_wr16(uint32_t off, uint16_t v)
{
    memcpy(regs + off, &v, 2);
    if (off == SIS_2D_CMD && busy_stuck && ece_clear_bits >= 0 && (v & ece_clear_bits) == ece_clear_bits)
        busy_stuck = 0;
    if (off == SIS_2D_CMD && (v & SIS_CMD_ECE))
        ece_stuck = 0;                      /* (an expansion clears 8284 D31: the P3's step 4) */
}

void sis_wr8(uint32_t off, uint8_t v)
{
    budget--;
    CHECK(budget >= 0);
    if (++in_flight > most_in_flight)
        most_in_flight = in_flight;
    regs[off] = v;
    if (off == SIS_3D_TEND) {
        CHECK(fired && !writes_after_fire);
        CHECK_EQ(v, 0xFF);
        tend_after_fire = 1;
    }
}

static float rf(float lo, float hi) { return lo + (hi - lo) * (float)rnd(100001) / 100000.0f; }

static int send(const sis_vertex *a, const sis_vertex *b, const sis_vertex *c)
{
    want[0] = a, want[1] = b, want[2] = c;
    return sis_tri(a, b, c);
}

static void random_vertex(sis_vertex *v)
{
    v->x = rf(-10, 650), v->y = rf(-10, 490), v->z = rf(0, 1), v->w = rf(0.25f, 1);
    v->argb = rnd(0x7FFFFFFF) * 2u + rnd(2), v->fs = rnd(0x7FFFFFFF);
    v->u = rf(-2, 2), v->v = rf(-2, 2);
}

static void triangles(void)
{
    sis_vertex v[3];
    int i, k, sent = 0, skipped = 0, before;
    /* every order and both windings of a triangle with the middle right of the long edge, and one with it left;
       flat-topped and flat-bottomed ones (two y's equal) */
    static const float shapes[][6] = {
        { 100, 100, 300, 200, 150, 400 },   /* middle right */
        { 300, 100, 100, 220, 260, 400 },   /* middle left */
        { 100, 100, 300, 100, 200, 300 },   /* flat top */
        { 200, 100, 100, 300, 300, 300 },   /* flat bottom */
        { 10.25f, 20.75f, 10.5f, 300.125f, 11, 150 },   /* thin, nearly vertical */
    };
    static const int perm[6][3] = { { 0, 1, 2 }, { 0, 2, 1 }, { 1, 0, 2 }, { 1, 2, 0 }, { 2, 0, 1 }, { 2, 1, 0 } };
    for (k = 0; k < (int)(sizeof shapes / sizeof shapes[0]); k++)
        for (i = 0; i < 6; i++) {
            int j;
            for (j = 0; j < 3; j++) {
                random_vertex(&v[j]);
                v[j].x = shapes[k][2 * perm[i][j]], v[j].y = shapes[k][2 * perm[i][j] + 1];
            }
            CHECK_EQ(send(&v[0], &v[1], &v[2]), 0);
        }
    /* no area: three on a line, two the same, all the same */
    random_vertex(&v[0]), random_vertex(&v[1]), random_vertex(&v[2]);
    v[0].x = 10, v[0].y = 10, v[1].x = 20, v[1].y = 20, v[2].x = 40, v[2].y = 40;
    before = triangles_checked;
    CHECK_EQ(send(&v[0], &v[1], &v[2]), 1);
    v[2] = v[1];
    CHECK_EQ(send(&v[0], &v[1], &v[2]), 1);
    CHECK_EQ(triangles_checked, before);
    for (i = 0; i < 3000; i++) {
        random_vertex(&v[0]), random_vertex(&v[1]), random_vertex(&v[2]);
        if (i % 7 == 0)
            v[1].y = v[0].y;                    /* (ties) */
        if (send(&v[0], &v[1], &v[2]) == 0)
            sent++;
        else
            skipped++;
    }
    CHECK(sent > 2900);
}

static void state_registers(void)
{
    sis_vertex v[3];
    sis_texture t;
    int i;
    random_vertex(&v[0]), random_vertex(&v[1]), random_vertex(&v[2]);
    v[0].x = 10, v[0].y = 10, v[1].x = 100, v[1].y = 20, v[2].x = 30, v[2].y = 90;
    sis_3d_target(0x100000, 1280, 16, 640, 480);
    sis_3d_zbuf(0x400000, 1280);
    sis_3d_depth(1, SIS_Z_LEQUAL, 1);
    sis_3d_blend(1, SIS_BF_SRC_ALPHA, SIS_BF_INV_SRC_ALPHA);
    sis_3d_fog(1, 0x123456);
    sis_3d_alpha_test(1, SIS_Z_GREATER, 0x80);
    want_fs = 1;
    CHECK_EQ(send(&v[0], &v[1], &v[2]), 0);
    CHECK_EQ(r32(SIS_3D_DSET), SIS_DSET_COPY_PEN | SIS_DSET_565 | 1280u);
    CHECK_EQ(r32(SIS_3D_DBASE), 0x100000u);
    CHECK_EQ(r32(SIS_3D_ZSET), SIS_ZSET_Z16 | 3u << 16 | 1280u);
    CHECK_EQ(r32(SIS_3D_ZBASE), 0x400000u);
    CHECK_EQ(r32(SIS_3D_MISC2), 5u << 28 | 4u << 24);
    CHECK_EQ(r32(SIS_3D_FOG), 1u << 24 | 0x123456u);
    CHECK_EQ(r32(SIS_3D_ASET), SIS_ASET_A8 | 4u << 24 | 0x80u << 16);
    CHECK_EQ(r32(SIS_3D_CLIP_TB), 479u);
    CHECK_EQ(r32(SIS_3D_CLIP_LR), 639u);
    CHECK_EQ(r32(SIS_3D_ENABLE), SIS_EN_ZTEST | SIS_EN_ZWRITE | SIS_EN_ATEST | SIS_EN_BLEND | SIS_EN_FOG);
    /* a destination without alpha: OpenGL's alpha 1 (DST_ALPHA -> ONE, ONE_MINUS_DST_ALPHA -> ZERO, SATURATE ->
       ZERO), unless raw */
    sis_3d_blend(1, SIS_BF_DST_ALPHA, SIS_BF_INV_DST_ALPHA);
    CHECK_EQ(send(&v[0], &v[1], &v[2]), 0);
    CHECK_EQ(r32(SIS_3D_MISC2), (uint32_t)SIS_BF_ZERO << 28 | (uint32_t)SIS_BF_ONE << 24);
    sis_3d_blend(1, SIS_BF_SRC_ALPHA_SAT, SIS_BF_DST_ALPHA);
    CHECK_EQ(send(&v[0], &v[1], &v[2]), 0);
    CHECK_EQ(r32(SIS_3D_MISC2), (uint32_t)SIS_BF_ONE << 28 | (uint32_t)SIS_BF_ZERO << 24);
    sis_3d_blend_raw = 1;
    sis_3d_blend(1, SIS_BF_INV_DST_ALPHA, SIS_BF_DST_ALPHA);
    CHECK_EQ(send(&v[0], &v[1], &v[2]), 0);
    CHECK_EQ(r32(SIS_3D_MISC2), (uint32_t)SIS_BF_DST_ALPHA << 28 | (uint32_t)SIS_BF_INV_DST_ALPHA << 24);
    sis_3d_blend_raw = 0;
    sis_3d_fog(0, 0), sis_3d_alpha_test(0, 0, 0), sis_3d_blend(0, 1, 0);
    want_fs = 0;

    /* a 64 x 32 RGB565 texture with mipmaps (7 levels) at 5 MB, LINEAR_MIPMAP_LINEAR, mirrored in u */
    memset(&t, 0, sizeof t);
    t.base = 0x500000, t.fmt = SIS_TEX_RGB565, t.lw = 6, t.lh = 5, t.levels = 7;
    t.mag_linear = 1, t.min_filter = SIS_MIN_LINEAR_MIP_LINEAR, t.wrap_u = SIS_WRAP_MIRROR, t.wrap_v = SIS_WRAP_REPEAT;
    t.env = SIS_ENV_MODULATE, t.persp = 1;
    sis_3d_texture(&t);
    sis_3d_tex_written();
    want_tex = 1;
    CHECK_EQ(send(&v[0], &v[1], &v[2]), 0);
    CHECK_EQ(r32(SIS_3D_TEX1), 0x51u << 24 | SIS_TEX1_MIRROR_U | SIS_TEX1_WRAP_V | 6u << 8 | SIS_TEX1_MAG_LINEAR |
                               SIS_TEX1_CLEAR_CACHE | 5u);
    CHECK_EQ(r32(SIS_3D_TEX2), 2u << 26 | 2u << 24);
    CHECK_EQ(r32(SIS_3D_TEX4), 6u << 28 | 5u << 24);
    CHECK_EQ(r32(SIS_3D_ENABLE), SIS_EN_ZTEST | SIS_EN_ZWRITE | SIS_EN_TEXMAP | SIS_EN_TEXCACHE | SIS_EN_LARGECACHE |
                                 SIS_EN_TEXPERSP);
    for (i = 0; i < 10; i++) {
        const int l = i < 6 ? i : 6;
        const int w = 64 >> l, pitch = w * 2 < 4 ? 4 : w * 2;
        uint32_t code = 0;
        while ((4u << code) < (uint32_t)pitch) code++;
        CHECK_EQ(r32(SIS_3D_TEXBASE(i)), 0x500000u + sis_tex_level_offset(&t, l));
        CHECK_EQ((r32(SIS_3D_TEXPITCH(i)) >> (i & 1 ? 0 : 16)) & 0x7FFu, code << 7);
        /* Utah-GLX's formula for 16-bit texels: 128 x (log2 w - 1), where that isn't negative */
        if (6 - l >= 1)
            CHECK_EQ(code << 7, 128u * (uint32_t)(6 - l - 1));
    }
    {   /* the cache cleared once only */
        CHECK_EQ(send(&v[0], &v[1], &v[2]), 0);
        CHECK_EQ(r32(SIS_3D_TEX1) & SIS_TEX1_CLEAR_CACHE, SIS_TEX1_CLEAR_CACHE);   /* (not sent again: unchanged) */
        sis_3d_depth(0, 0, 0);
        CHECK_EQ(send(&v[0], &v[1], &v[2]), 0);
        CHECK_EQ(r32(SIS_3D_TEX1) & SIS_TEX1_CLEAR_CACHE, 0u);
    }
    {   /* the clip, the raster operation, the texture colour, a raw environment (SI4's) */
        sis_3d_clip(10, 20, 110, 220);
        sis_3d_rop(SIS_ROP_NOP);
        sis_3d_tex_colour(0x123456u);
        t.env = SIS_ENV_RAW(4, 2);
        sis_3d_texture(&t);
        CHECK_EQ(send(&v[0], &v[1], &v[2]), 0);
        CHECK_EQ(r32(SIS_3D_CLIP_TB), 20u << 13 | 219u);
        CHECK_EQ(r32(SIS_3D_CLIP_LR), 10u << 13 | 109u);
        CHECK_EQ(r32(SIS_3D_DSET) >> 24, (uint32_t)SIS_ROP_NOP);
        CHECK_EQ(r32(SIS_3D_TEXCR), 0x123456u);
        CHECK_EQ(r32(SIS_3D_TEX2), 4u << 26 | 2u << 24);
        sis_3d_rop(SIS_ROP_COPY);
        sis_3d_tex_colour(0xFFFFFFu);
        sis_3d_target(0, 1280, 16, 640, 480);
        t.env = SIS_ENV_MODULATE;
        sis_3d_texture(&t);
        CHECK_EQ(send(&v[0], &v[1], &v[2]), 0);
        CHECK_EQ(r32(SIS_3D_DSET) >> 24, (uint32_t)SIS_ROP_COPY);
        CHECK_EQ(r32(SIS_3D_CLIP_TB), 479u);
    }
    {   /* GL's filters to the chip's codes: 3 and 4 swapped (the P3: the chip's 4 blends levels) */
        static const int want[6] = { 0, 1, 2, 4, 3, 5 };
        int f;
        for (f = 0; f < 6; f++) {
            t.min_filter = f;
            sis_3d_texture(&t);
            CHECK_EQ(send(&v[0], &v[1], &v[2]), 0);
            CHECK_EQ(r32(SIS_3D_TEX1) & 7u, (uint32_t)want[f]);
        }
        t.min_filter = SIS_MIN_LINEAR_MIP_LINEAR;
        sis_3d_texture(&t);
    }
    /* flat shading: vertex c's position in the sort */
    sis_3d_texture(NULL), want_tex = 0;
    sis_3d_flat(1), want_flat = 1;
    triangles();
    sis_3d_flat(0), want_flat = 0;
    /* a bias on x and y */
    sis_3d_xy_bias = -0.5f;
    triangles();
    sis_3d_xy_bias = 0;
}

/* The span-start centring: each attribute moved half its x gradient, against the scan direction's error (colours
 * and V: +0.5 scanning right, -0.5 scanning left; U raised by half of |dU/dx| either way) */
static void span_fix(void)
{
    sis_vertex v[3];
    sis_texture t;
    int i;
    memset(v, 0, sizeof v);
    v[0].x = 0, v[0].y = 0, v[1].x = 100, v[1].y = 0, v[2].x = 0, v[2].y = 100;     /* (scans right: dir 0) */
    v[0].argb = 0xFF000000u, v[1].argb = 0xFFC80000u, v[2].argb = 0xFF000000u;   /* red 0, 200, 0: 2 a pixel in x */
    for (i = 0; i < 3; i++)
        v[i].w = 1, v[i].u = v[i].x / 100.0f, v[i].v = v[i].x / 50.0f;          /* u 0.01, v 0.02 a pixel in x */
    memset(&t, 0, sizeof t);
    t.fmt = SIS_TEX_RGB565, t.lw = t.lh = 6, t.levels = 1, t.base = 0x500000;
    sis_3d_texture(&t);
    want_tex = 1;
    sis_3d_span_fix = 1;
    CHECK_EQ(send(&v[0], &v[1], &v[2]), 0);
    CHECK_EQ((r32(SIS_3D_VERTEX(0) + SIS_3D_V_ARGB) >> 16) & 255, 1);
    CHECK_EQ((r32(SIS_3D_VERTEX(1) + SIS_3D_V_ARGB) >> 16) & 255, 201);
    CHECK_EQ((r32(SIS_3D_VERTEX(2) + SIS_3D_V_ARGB) >> 16) & 255, 1);
    CHECK(fabs(fl(SIS_3D_VERTEX(0) + SIS_3D_V_U) - 0.005) < 1e-6);
    CHECK(fabs(fl(SIS_3D_VERTEX(1) + SIS_3D_V_U) - 1.005) < 1e-6);
    CHECK(fabs(fl(SIS_3D_VERTEX(0) + SIS_3D_V_V) - 0.01) < 1e-6);
    /* mirrored left to right: scans left (dir 1): colours and V -0.5, U still +0.5 */
    v[1].x = -100, v[1].u = -1.0f, v[1].v = -2.0f;
    v[0].argb = 0xFF100000u, v[1].argb = 0xFFD80000u, v[2].argb = 0xFF100000u;   /* (red 16, 216: -2 a pixel in x) */
    CHECK_EQ(send(&v[0], &v[1], &v[2]), 0);
    CHECK(sis_3d_last_primset & SIS_PRIM_DIR_RL);
    CHECK_EQ((r32(SIS_3D_VERTEX(0) + SIS_3D_V_ARGB) >> 16) & 255, 17);   /* 16 - 0.5 x (-2) */
    CHECK_EQ((r32(SIS_3D_VERTEX(1) + SIS_3D_V_ARGB) >> 16) & 255, 217);
    CHECK(fabs(fl(SIS_3D_VERTEX(0) + SIS_3D_V_U) - 0.005) < 1e-6);        /* u 0.01 a pixel: +0.5 x 0.01 */
    CHECK(fabs(fl(SIS_3D_VERTEX(0) + SIS_3D_V_V) + 0.01) < 1e-6);         /* v: -0.5 x (+0.02) */
    /* u falling along x: U still raised by half of |dU/dx|, either way the span runs */
    v[0].u = 1.0f, v[1].u = 2.0f, v[2].u = 1.0f;                                  /* (dir 1, x -100: -0.01 a pixel) */
    CHECK_EQ(send(&v[0], &v[1], &v[2]), 0);
    CHECK(fabs(fl(SIS_3D_VERTEX(0) + SIS_3D_V_U) - 1.005) < 1e-6);
    CHECK(fabs(fl(SIS_3D_VERTEX(1) + SIS_3D_V_U) - 2.005) < 1e-6);
    v[1].x = 100;                                                                 /* (dir 0, +0.01 a pixel) */
    v[0].u = 1.0f, v[1].u = 0.0f, v[2].u = 1.0f;                                  /* (u -0.01 a pixel) */
    CHECK_EQ(send(&v[0], &v[1], &v[2]), 0);
    CHECK(!(sis_3d_last_primset & SIS_PRIM_DIR_RL));
    CHECK(fabs(fl(SIS_3D_VERTEX(0) + SIS_3D_V_U) - 1.005) < 1e-6);
    CHECK(fabs(fl(SIS_3D_VERTEX(1) + SIS_3D_V_U) - 0.005) < 1e-6);
    sis_3d_span_fix = 0;
    sis_3d_texture(NULL);
    want_tex = 0;
}

/* The queue's disciplines against a queue like the P3's (3776 units at idle): SIS_QM_POLL never more than
 * sis_3d_queue_limit writes in flight (with no limit, up to the whole room); SIS_QM_DRAIN writes only from idle, up
 * to the limit; SIS_QM_SYNC one triangle (and its state) at a time */
static void queue_limit(void)
{
    static const struct { int mode; uint32_t limit; long most; } q[] = {
        { SIS_QM_POLL, 1024, 1024 }, { SIS_QM_POLL, 256, 256 }, { SIS_QM_POLL, 3584, 3584 }, { SIS_QM_POLL, 0, 3776 },
        { SIS_QM_DRAIN, 1024, 1024 }, { SIS_QM_DRAIN, 0, 3776 }, { SIS_QM_SYNC, 1024, 56 } };
    sis_vertex v[3];
    unsigned k;
    int i, j;
    drain_model = 1, in_flight = 0;
    sis_3d_end();
    CHECK_EQ(sis_3d_begin(), 0);
    CHECK_EQ(sis_3d_queue_idle, 3776);
    sis_3d_target(0, 1280, 16, 640, 480);
    for (k = 0; k < sizeof q / sizeof q[0]; k++) {
        sis_3d_queue_mode = q[k].mode, sis_3d_queue_limit = q[k].limit, most_in_flight = 0;
        for (i = 0; i < 400; i++) {
            for (j = 0; j < 3; j++) {
                memset(&v[j], 0, sizeof v[j]);
                v[j].x = (float)rnd(600), v[j].y = (float)rnd(400), v[j].w = 1, v[j].argb = 0xFF808080u;
            }
            if (i % 50 == 0)
                sis_3d_blend(i % 100 == 0, SIS_BF_ONE, SIS_BF_ZERO);     /* (the state now and then) */
            CHECK_EQ(send(&v[0], &v[1], &v[2]), 0);    /* (send: want[] the vertices checked) */
            if (q[k].mode == SIS_QM_SYNC)
                CHECK_EQ(in_flight, 0);
        }
        CHECK(most_in_flight <= q[k].most);
        if (q[k].mode != SIS_QM_SYNC)
            CHECK(most_in_flight > q[k].most - 100);    /* (and it does fill to the limit) */
        CHECK_EQ(sis_sync(1000000), 0);
    }
    /* the state sent only from idle when asked */
    sis_3d_queue_mode = SIS_QM_POLL, sis_3d_queue_limit = 0, sis_3d_idle_before_state = 1;
    for (i = 0; i < 40; i++) {
        for (j = 0; j < 3; j++) {
            memset(&v[j], 0, sizeof v[j]);
            v[j].x = (float)rnd(600), v[j].y = (float)rnd(400), v[j].w = 1, v[j].argb = 0xFF808080u;
        }
        sis_3d_blend(i & 1, SIS_BF_ONE, SIS_BF_ZERO);
        state_sent_busy = 0;
        CHECK_EQ(send(&v[0], &v[1], &v[2]), 0);    /* (send: want[] the vertices checked) */
        CHECK_EQ(state_sent_busy, 0);
    }
    sis_3d_idle_before_state = 0;
    sis_3d_queue_mode = SIS_QM_POLL, sis_3d_queue_limit = 0;
    drain_model = 0, in_flight = 0;
}

/* sis_3d_clear: two flat triangles over the rectangle, untextured, unblended, the depth test ALWAYS and written,
 * colour written (ROP COPY) or kept (NOP); the caller's state sent again before its next triangle */
static void clear_3d(void)
{
    sis_vertex v[3];
    int i;
    sis_3d_target(0, 1280, 16, 640, 480);
    sis_3d_blend(1, SIS_BF_SRC_ALPHA, SIS_BF_INV_SRC_ALPHA);
    sis_3d_fog(1, 0x102030);
    sis_3d_depth(1, SIS_Z_LESS, 0);
    skip_fire_checks = 1;
    i = triangles_checked;
    CHECK_EQ(sis_3d_clear(10, 20, 110, 220, 1, 0xFF336699u, 1, 0.5f), 0);
    CHECK_EQ(triangles_checked - i, 2);
    CHECK_EQ(r32(SIS_3D_ENABLE) & (SIS_EN_TEXMAP | SIS_EN_BLEND | SIS_EN_ATEST | SIS_EN_FOG | SIS_EN_DITHER), 0u);
    CHECK_EQ(r32(SIS_3D_ENABLE) & (SIS_EN_ZTEST | SIS_EN_ZWRITE), SIS_EN_ZTEST | SIS_EN_ZWRITE);
    CHECK_EQ((r32(SIS_3D_ZSET) >> 16) & 7u, (uint32_t)SIS_Z_ALWAYS);
    CHECK_EQ(r32(SIS_3D_DSET) >> 24, (uint32_t)SIS_ROP_COPY);
    CHECK_EQ(r32(SIS_3D_CLIP_TB), 20u << 13 | 219u);
    CHECK_EQ(r32(SIS_3D_CLIP_LR), 10u << 13 | 109u);
    for (i = 0; i < 3; i++) {
        const uint32_t vb = SIS_3D_VERTEX(i);
        const float x = fl(vb + SIS_3D_V_X) - sis_3d_xy_bias, y = fl(vb + SIS_3D_V_Y) - sis_3d_xy_bias;
        CHECK_EQ(r32(vb + SIS_3D_V_ARGB), 0xFF336699u);
        CHECK(fl(vb + SIS_3D_V_Z) == 0.5f);
        CHECK((x == 10.0f || x == 110.0f) && (y == 20.0f || y == 220.0f));
    }
    CHECK_EQ(sis_3d_clear(0, 0, 640, 480, 0, 0, 1, 1.0f), 0);     /* (depth only: the colour kept) */
    CHECK_EQ(r32(SIS_3D_DSET) >> 24, (uint32_t)SIS_ROP_NOP);
    CHECK(fl(SIS_3D_VERTEX(0) + SIS_3D_V_Z) == SIS_3D_Z_MAX);
    CHECK_EQ(sis_3d_clear(5, 5, 5, 9, 1, 0, 1, 0.0f), 0);         /* (empty: nothing sent) */
    skip_fire_checks = 0;
    memset(v, 0, sizeof v);                 /* (the caller's state again) */
    v[0].x = 0, v[0].y = 0, v[1].x = 50, v[1].y = 0, v[2].x = 0, v[2].y = 50;
    for (i = 0; i < 3; i++)
        v[i].w = 1, v[i].argb = 0xFF808080u, v[i].fs = 0xFF000000u;
    want_fs = 1;
    CHECK_EQ(send(&v[0], &v[1], &v[2]), 0);
    want_fs = 0;
    CHECK_EQ(r32(SIS_3D_ENABLE) & (SIS_EN_BLEND | SIS_EN_FOG | SIS_EN_ZTEST), SIS_EN_BLEND | SIS_EN_FOG | SIS_EN_ZTEST);
    CHECK_EQ(r32(SIS_3D_ENABLE) & SIS_EN_ZWRITE, 0u);
    CHECK_EQ((r32(SIS_3D_ZSET) >> 16) & 7u, (uint32_t)SIS_Z_LESS);
    CHECK_EQ(r32(SIS_3D_DSET) >> 24, (uint32_t)SIS_ROP_COPY);
    CHECK_EQ(r32(SIS_3D_CLIP_TB), 479u);
    sis_3d_blend(0, SIS_BF_ONE, SIS_BF_ZERO), sis_3d_fog(0, 0), sis_3d_depth(0, SIS_Z_ALWAYS, 0);
}

/* The waits' clock (queue.c's sis_wait_over): not read in the first 256 polls, then every 64; a jump forward (IRQ
 * 0's ticks caught up) doesn't end a wait before its polls are done; a real time-out does end it */
static void wait_clock(void)
{
    sis_wait w = { 0, 0, 0 };
    uint32_t i, reads0 = clock_reads;
    for (i = 0; i < 255; i++)
        CHECK_EQ(sis_wait_over(&w, 1000, 4000), 0);
    CHECK_EQ(clock_reads, reads0);                          /* (none yet) */
    CHECK_EQ(sis_wait_over(&w, 1000, 4000), 0);             /* (the 256th: the clock started) */
    CHECK_EQ(clock_reads, reads0 + 1);
    clock_jump = 600000;                                    /* (600 ms at once) */
    for (i = 0; i < 1000; i++)
        CHECK_EQ(sis_wait_over(&w, 1000, 4000), 0);         /* (the time over, but only 1256 polls) */
    CHECK(clock_reads - reads0 <= 1 + 1000 / 64 + 1);
    for (i = 0; i < 2743; i++)
        CHECK_EQ(sis_wait_over(&w, 1000, 4000), 0);
    for (i = 0; i < 64 && !sis_wait_over(&w, 1000, 4000); i++)
        ;
    CHECK(i < 64);                                          /* (4000 polls and the time over: done) */
    CHECK(w.polls >= 4000 && w.elapsed >= 1000);
}

/* recover.c: an engine stuck with 8284 D31 set; the steps in order until it reads idle; the registers the steps
 * touch as they found them */
static int steps_heard;
static void heard(int n, const sis_engine_state *b, const sis_engine_state *a, int idle)
{
    (void)b, (void)a;
    steps_heard++;
    CHECK_EQ(n, steps_heard);
    CHECK_EQ(idle, !busy_stuck);
}

static void recovery(void)
{
    const uint8_t sr39 = sr[SIS_SR_3D], sr27 = sr[SIS_SR_ENGINE], sr2c = sr[SIS_SR_TQ_BASE], sr00 = sr[0];
    sis_engine_state s;
    uint32_t stray0;
    busy_stuck = 0, ece_stuck = 0, sis_ece_pending = 0;
    CHECK_EQ(sis_recover(heard), 0);                        /* (idle: nothing tried) */
    CHECK_EQ(steps_heard, 0);
    /* 8284 D31 set with no expansion of ours out (3D drawing sets it: the P3, 380ea39): idle, counted, left alone */
    ece_stuck = 1, stray0 = sis_ece_stray;
    sis_engine_read(&s);
    CHECK(s.idle && (s.dst & SIS_2D_ECE_BUSY));
    CHECK(sis_ece_stray > stray0);
    CHECK_EQ(sis_sync(1000), 0);
    /* ... but while an expansion of ours is out it counts, until it reads clear */
    sis_ece_pending = 1;
    sis_engine_read(&s);
    CHECK(!s.idle);
    ece_stuck = 0;
    sis_engine_read(&s);
    CHECK(s.idle);
    CHECK_EQ(sis_ece_pending, 0);
    /* D31 left set (3D drawing): sis_ece_flush clears it by an expansion; not set: nothing done */
    ece_stuck = 1, stray0 = sis_ece_flushes;
    CHECK_EQ(sis_ece_flush(), 1);
    CHECK_EQ(ece_stuck, 0);
    CHECK_EQ(sis_ece_flushes, stray0 + 1);
    CHECK_EQ(sis_ece_flush(), 0);
    CHECK_EQ(sis_ece_pending, 0);
    /* a busy bit stuck: the steps until a command with the bits clears it */
    busy_stuck = 1, ece_clear_bits = SIS_CMD_ECE, steps_heard = 0, sis_dead = 1;
    sis_engine_read(&s);
    CHECK(!s.idle);
    CHECK_EQ(sis_recover(heard), 4);                        /* (cleared by the expansion) */
    CHECK_EQ(steps_heard, 4);
    CHECK_EQ(sis_dead, 0);
    CHECK_EQ(r32(SIS_2D_DST), SIS_STAGING_OFF + 0xFF00u);   /* (in the staging area, off screen) */
    busy_stuck = 1, ece_clear_bits = 0, steps_heard = 0;    /* (any command clears it: the fill does) */
    CHECK_EQ(sis_recover(heard), 3);
    busy_stuck = 1, ece_clear_bits = -1, steps_heard = 0;   /* (never) */
    CHECK_EQ(sis_recover(heard), -1);
    CHECK_EQ(steps_heard, SIS_RECOVER_STEPS);
    CHECK_EQ(sr[SIS_SR_3D], sr39);                          /* (each step's registers as found) */
    CHECK_EQ(sr[SIS_SR_ENGINE], sr27 | 0x40);
    CHECK_EQ(sr[SIS_SR_TQ_BASE], sr2c);
    CHECK_EQ(sr[0], sr00 | 0x03);
    busy_stuck = 0, steps_heard = 0, sis_dead = 0, sis_ece_pending = 0;
}

/* The Turbo Queue off while 3D is on (sis_3d_tq 0), back as it was after; kept with sis_3d_tq 1 */
static void turbo_queue(void)
{
    sis_3d_end();
    sis.tq = 1;
    CHECK_EQ(sis_3d_begin(), 0);
    CHECK_EQ(sis.tq, 0);
    CHECK_EQ(sr[SIS_SR_ENGINE] & 0x80, 0);
    sis_3d_end();
    CHECK_EQ(sis.tq, 1);
    CHECK_EQ(sr[SIS_SR_ENGINE] & 0x80, 0x80);
    sis_3d_tq = 1;
    CHECK_EQ(sis_3d_begin(), 0);
    CHECK_EQ(sis.tq, 1);
    CHECK_EQ(sr[SIS_SR_TQ_SPLIT] & 3, 3);
    sis_3d_end();
    CHECK_EQ(sis.tq, 1);
    sis_3d_tq = 0;
    (void)sis_tq(0);
    CHECK_EQ(sis_3d_begin(), 0);
    CHECK_EQ(sis.tq, 0);
    sis_3d_end();
    CHECK_EQ(sis.tq, 0);
    CHECK_EQ(sis_3d_begin(), 0);
}

static void texture_layout(void)
{
    sis_texture t;
    int lw, l;
    static uint8_t texels[512 * 512 * 4];
    memset(&t, 0, sizeof t);
    for (lw = 0; lw <= 9; lw++) {
        t.fmt = SIS_TEX_L8, t.lw = lw, t.lh = lw > 2 ? lw - 2 : 0, t.levels = lw + 1;
        for (l = 0; l < t.levels; l++) {
            const int w = sis_tex_level_w(&t, l);
            CHECK_EQ(sis_tex_level_offset(&t, l) % 32u, 0u);
            CHECK(sis_tex_pitch(&t, l) >= 4 && sis_tex_pitch(&t, l) >= w);
            if (lw - l >= 2)                    /* Utah-GLX's 8-bit formula: 128 x (log2 w - 2) */
                CHECK_EQ(sis_tex_pitch_code(sis_tex_pitch(&t, l)), 128u * (uint32_t)(lw - l - 2));
            if (l)
                CHECK(sis_tex_level_offset(&t, l) >= sis_tex_level_offset(&t, l - 1) +
                      (uint32_t)sis_tex_pitch(&t, l - 1) * (uint32_t)sis_tex_level_h(&t, l - 1));
        }
    }
    /* a load: rows at the level's pitch, padding zero, through the 8 MB */
    memset(&t, 0, sizeof t);
    t.base = 0x600040, t.fmt = SIS_TEX_ARGB4444, t.lw = 3, t.lh = 1, t.levels = 4;
    for (l = 0; l < 64; l++)
        texels[l] = (uint8_t)(l + 1);
    memset(vram + 0x600000, 0xEE, 4096);
    CHECK_EQ(sis_tex_load(&t, 0, texels), 0);
    CHECK_EQ(memcmp(vram + 0x600040, texels, 16), 0);              /* 8 texels x 2 bytes, pitch 16 */
    CHECK_EQ(memcmp(vram + 0x600050, texels + 16, 16), 0);
    CHECK_EQ(sis_tex_load(&t, 3, texels), 0);                       /* 1 x 1: a row padded to 4 bytes */
    CHECK_EQ(vram[0x600040 + sis_tex_level_offset(&t, 3)], 1);
    CHECK_EQ(vram[0x600040 + sis_tex_level_offset(&t, 3) + 2], 0);
    t.base = 0x7FFFF0;
    CHECK(sis_tex_load(&t, 0, texels) < 0);                         /* (past the 8 MB) */
}

int unit_main(void)
{
    vram = calloc(1, 8u << 20);
    if (!vram)
        return 1;
    sis.fb = vram, sis.mmio = regs;
    sis.vram_bytes = sis.fb_bytes = 8u << 20;
    sis.mode_bpp = 16;
    sis_3d_span_fix = 0;                    /* (the slots checked as given; span_fix checks the centring) */
    CHECK_EQ(sis_3d_begin(), 0);
    CHECK_EQ(sr[SIS_SR_3D] & 4, 4);
    CHECK_EQ(sis.d3, 1);
    sis_3d_target(0, 1280, 16, 640, 480);
    triangles();
    state_registers();
    texture_layout();
    span_fix();
    CHECK(zero_room > 10 && status_reads > 100);
    queue_limit();
    turbo_queue();
    wait_clock();
    recovery();
    clear_3d();
    CHECK_EQ(sis_dead, 0);
    sis_3d_end();
    CHECK_EQ(sr[SIS_SR_3D] & 4, 0);
    printf("%d triangles checked, %d TSTATUS reads (%d with no room), %lu queue waits\n", triangles_checked,
           status_reads, zero_room, (unsigned long)sis_3d_queue_waits);
    free(vram);
    return 0;
}
