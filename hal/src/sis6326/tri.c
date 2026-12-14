/* tri.c - the SiS 6326's 3D engine by register writes (docs/sis6326.md, SI2). Facts from Utah-GLX's sis6326 driver
 * (sis6326tri.c's set-up and write order, sis6326state.c's state registers, sis6326regs.h; MIT), register meanings
 * from SiS's data sheet (a private reference); see ~/bench-archive/sis6326-src/notes/sis6326.md §5.
 *
 * A triangle: TPRIMSET (which slot is the top, middle and bottom vertex, the scan direction, Gouraud or flat from a
 * slot, the fire on vertex c's ARGB), then each slot's FS, Z, X, Y, U, V, W and ARGB, vertex c's ARGB last (it fires
 * the engine), then TEND. The host's whole share of the set-up is the sort by y and the direction bit: right to left
 * when the middle vertex lies on or left of the top-bottom edge (Utah-GLX's test). The state registers go before the
 * next triangle whenever they changed. Every register write is counted against the 3D queue's room, read from
 * TSTATUS (D[27:16], 8-byte entries; one entry a write assumed, which is the safe reading); each wait is bounded and
 * one that runs out stops the engine (sis_dead). */
#include "sis6326/sis6326.h"
#include "sis6326/regs_sis6326.h"
#include "mga/sys.h"
#include "mga/prof.h"
#include <string.h>

/* Stage timers (DOS-GL's make PROF=1; DGL-PROF lines with DGL_STATS=2), the Matrox set-up's stages reused: splane
 * is sis_tri's arithmetic (sort, direction, gradients, the span start's centring), sinc its register writes, strap
 * the state registers (emit), fifo the waits for the queue's room (room) and for idle (queue.c's sis_sync); wr
 * counts the register writes, fiford the TSTATUS reads. Nothing in other builds. */
#ifdef MGA_PROF
#  define WAIT_BEGIN(o, t0) ((o) = prof_switch(PROF_FIFO), (t0) = prof_rdtsc())
#  define WAIT_END(o, t0)   (prof_wcyc[PROF_W_FIFO] += prof_rdtsc() - (t0), prof_wn[PROF_W_FIFO]++, prof_back(o))
#  define TSTATUS_READ()    (prof_fifo_rd++)
#  define WRITES(n)         (prof_wr += (n))
#else
#  define WAIT_BEGIN(o, t0) ((void)(o), (void)(t0))
#  define WAIT_END(o, t0)   ((void)(o), (void)(t0))
#  define TSTATUS_READ()    ((void)0)
#  define WRITES(n)         ((void)0)
#endif

/* (the P3, 2026-12-11: the chip samples pixels at whole coordinates, so OpenGL's centres need -0.5) */
float sis_3d_xy_bias = -0.5f, sis_3d_uv_bias;
float sis_3d_zmul = 1.0f;
float sis_3d_tex_dx, sis_3d_tex_dy;
int sis_3d_span_fix = 1;
int sis_3d_blend_raw;
uint32_t sis_3d_last_primset, sis_3d_triangles, sis_3d_queue_waits;
uint32_t sis_3d_queue_limit = 0u, sis_3d_queue_low = 0xFFFFu, sis_3d_queue_idle, sis_3d_poll_gap;
int sis_3d_queue_mode = SIS_QM_POLL, sis_3d_idle_before_state, sis_3d_tex_cache = 2, sis_3d_tq, sis_3d_tq_split = 3;
static int tq_before_3d;                    /* (the Turbo Queue as sis_3d_begin found it, for sis_3d_end) */
extern uint32_t sis_queue_credits;          /* (queue.c: room known free; a 2D command zeroes it) */

static struct tri_state {
    uint32_t zset, zbase, dset, dbase, aset, fog, clip_tb, clip_lr;
    uint32_t tex1, tex2, tex4, texbase[10], texpitch[5], border, texcr;
    uint32_t rop_x;                         /* TROP (DSET 27:24) XOR COPY_PEN's 0xC: zero is COPY_PEN */
    int ztest, zwrite, atest, blend, fog_on, spec, dither, flat, tex_on, persp, extra;
    int src, dst, dst_alpha;                /* (the blend's codes; whether the destination keeps alpha) */
    int dirty, clear_cache;
    float tw, th;                           /* the texture's size, for sis_3d_uv_bias */
} st;

static int stop(const char *why)
{
    sis_dead = 1;
    sis_dead_why = why;
    sis_dead_tstatus = sis_rd32(SIS_3D_STATUS);
    sis_dead_status = (uint16_t)(sis_dead_tstatus >> 16);
    return -1;
}

/* sis_3d_poll_gap's pause: CPU cycles by the time stamp counter, no bus access (DJGPP; nothing elsewhere) */
static void poll_gap(void)
{
#if defined(__DJGPP__)
    uint32_t t0, t;
    __asm__ __volatile__("rdtsc" : "=a"(t0) : : "edx");
    do
        __asm__ __volatile__("rdtsc" : "=a"(t) : : "edx");
    while (t - t0 < sis_3d_poll_gap);
#endif
}

/* Room for n writes in the 3D queue (bounded: queue.c's sis_wait_over, the clock read seldom; one register a
 * poll, so 4 polls a microsecond of the bound). SIS_QM_DRAIN: from idle, up to the limit; else what TSTATUS says,
 * less the reserve that keeps no more than sis_3d_queue_limit units in flight */
static int room(uint32_t n)
{
    sis_wait w = { 0, 0, 0 };
    int waited = 0, prof_o = 0;
    uint64_t prof_t0 = 0;
    if (sis_dead)
        return -1;
    if (sis_queue_credits >= n) {
        sis_queue_credits -= n;
        return 0;
    }
    if (sis_3d_queue_mode == SIS_QM_DRAIN) {
        uint32_t now;
        sis_3d_queue_waits++;
        if (sis_sync(SIS_WAIT_US) < 0)
            return stop("the 3D engine never went idle");
        now = SIS_3D_STATUS_FREE(sis_rd32(SIS_3D_STATUS));
        if (now < sis_3d_queue_low)
            sis_3d_queue_low = now;
        sis_queue_credits = sis_3d_queue_limit && sis_3d_queue_limit < now ? sis_3d_queue_limit : now;
        if (sis_queue_credits < n)
            return stop("the idle 3D queue had no room");
        sis_queue_credits -= n;
        return 0;
    }
    for (;;) {
        const uint32_t now = SIS_3D_STATUS_FREE(sis_rd32(SIS_3D_STATUS));
        const uint32_t idle = sis_3d_queue_idle ? sis_3d_queue_idle : 0xEC0u;
        const uint32_t keep = sis_3d_queue_limit && sis_3d_queue_limit < idle ? idle - sis_3d_queue_limit : 0u;
        TSTATUS_READ();
        if (now < sis_3d_queue_low)
            sis_3d_queue_low = now;
        sis_queue_credits = now > keep ? now - keep : 0u;
        if (sis_queue_credits >= n) {
            sis_queue_credits -= n;
            if (waited)
                WAIT_END(prof_o, prof_t0);
            return 0;
        }
        if (!waited++) {
            sis_3d_queue_waits++;
            WAIT_BEGIN(prof_o, prof_t0);
        }
        if (sis_3d_poll_gap)
            poll_gap();
        if (sis_wait_over(&w, SIS_WAIT_US, 4u * SIS_WAIT_US)) {
            WAIT_END(prof_o, prof_t0);
            sis_dead_polls = w.polls, sis_dead_us = w.elapsed;
            return stop("the 3D queue never had room");
        }
    }
}

uint32_t sis_3d_status(void) { return sis.mmio && sis.mode_bpp ? sis_rd32(SIS_3D_STATUS) : 0; }

int sis_3d_sync(uint32_t timeout_us) { return sis_sync(timeout_us); }

int sis_3d_begin(void)
{
    const int tq = sis.tq;
    if (!sis.mmio || !sis.mode_bpp || sis_dead)
        return -1;
    if (sis_sync(SIS_WAIT_US) < 0)
        return -1;
    if (tq)
        (void)sis_tq(0);
    tq_before_3d = tq;
    sis_tq_split = sis_3d_tq_split;         /* (3, Utah-GLX's: 2D 4 KB, 3D 28 KB) */
    sis_sr_write(SIS_SR_3D, (uint8_t)(sis_sr_read(SIS_SR_3D) | 0x04));
    sis.d3 = 1;
    if (tq && sis_3d_tq)                    /* (off by default: the P3 lost triangles through it) */
        (void)sis_tq(1);
    sis_queue_credits = 0;
    if (sis_sync(SIS_WAIT_US) == 0)         /* (the room at idle: the limit's base) */
        sis_3d_queue_idle = SIS_3D_STATUS_FREE(sis_rd32(SIS_3D_STATUS));
    memset(&st, 0, sizeof st);
    st.src = SIS_BF_SRC_ALPHA, st.dst = SIS_BF_INV_SRC_ALPHA;    /* (Utah-GLX's default, off) */
    st.texcr = 0x00FFFFFFu;
    st.dirty = 1;
    return 0;
}

void sis_3d_end(void)
{
    if (!sis.d3)
        return;
    (void)sis_sync(SIS_WAIT_US);
    if (sis.tq)
        (void)sis_tq(0);
    sis_sr_write(SIS_SR_3D, (uint8_t)((sis_sr_read(SIS_SR_3D) & ~0x04) | (sis_found_sr[SIS_SR_3D] & 0x04)));
    sis.d3 = 0;
    sis_tq_split = 0;
    if (tq_before_3d)                       /* (2D's Turbo Queue as it was) */
        (void)sis_tq(1);
}

void sis_3d_target(uint32_t off, int pitch_bytes, int bpp, int w, int h)
{
    st.dset = ((st.rop_x ^ SIS_ROP_COPY) & 15u) << 24 |
              (bpp == 16 ? SIS_DSET_565 : bpp == 15 ? SIS_DSET_555 : SIS_DSET_8) | ((uint32_t)pitch_bytes & 0x3FFFu);
    st.dst_alpha = 0;                       /* (565, 555 and 8 bits keep none) */
    st.dbase = off & 0x7FFFFFu;
    st.clip_tb = 0u << 13 | (uint32_t)((h - 1) & 0x1FFF);
    st.clip_lr = 0u << 13 | (uint32_t)((w - 1) & 0x1FFF);
    st.dirty = 1;
}

void sis_3d_clip(int x0, int y0, int x1, int y1)
{
    if (x1 <= x0 || y1 <= y0)               /* (empty: the caller draws nothing; the chip's clip is inclusive) */
        x1 = x0 + 1, y1 = y0 + 1;
    st.clip_tb = (uint32_t)(y0 & 0x1FFF) << 13 | (uint32_t)((y1 - 1) & 0x1FFF);
    st.clip_lr = (uint32_t)(x0 & 0x1FFF) << 13 | (uint32_t)((x1 - 1) & 0x1FFF);
    st.dirty = 1;
}

void sis_3d_rop(int rop)
{
    st.rop_x = ((uint32_t)rop ^ SIS_ROP_COPY) & 15u;
    st.dset = (st.dset & ~(15u << 24)) | ((uint32_t)rop & 15u) << 24;
    st.dirty = 1;
}

void sis_3d_tex_colour(uint32_t rgb)
{
    st.texcr = rgb & 0xFFFFFFu;
    st.dirty = 1;
}

/* A rectangle cleared by the 3D engine (two flat triangles, the state the caller had put back after): colour
 * written (argb) or kept (ROP NOP), depth written at z (the test ALWAYS) or not. The 2D engine's fills of the
 * depth buffer between frames of 3D drawing left 8284 D31 stuck on the P3 (GLBENCH, b35c811): clears while 3D is
 * on go this way. */
int sis_3d_clear(int x0, int y0, int x1, int y1, int colour, uint32_t argb, int depth, float z)
{
    const int rop = colour ? SIS_ROP_COPY : SIS_ROP_NOP;
    sis_vertex v[4];
    int rc, i;
    if (x1 <= x0 || y1 <= y0 || (!colour && !depth))
        return 0;
    {
        const struct tri_state keep = st;
        st.tex_on = 0, st.blend = 0, st.atest = 0, st.fog_on = 0, st.spec = 0, st.dither = 0, st.flat = 0;
        st.ztest = depth, st.zwrite = depth;
        st.zset = (st.zset & ~0x00070000u) | (uint32_t)SIS_Z_ALWAYS << 16;
        st.dset = (st.dset & ~(15u << 24)) | (uint32_t)rop << 24;
        st.clip_tb = (uint32_t)(y0 & 0x1FFF) << 13 | (uint32_t)((y1 - 1) & 0x1FFF);
        st.clip_lr = (uint32_t)(x0 & 0x1FFF) << 13 | (uint32_t)((x1 - 1) & 0x1FFF);
        st.dirty = 1;
        memset(v, 0, sizeof v);
        for (i = 0; i < 4; i++) {
            v[i].x = (float)(i == 1 || i == 2 ? x1 : x0), v[i].y = (float)(i >= 2 ? y1 : y0);
            v[i].z = z, v[i].w = 1.0f, v[i].argb = argb, v[i].fs = 0xFF000000u;
        }
        rc = sis_tri(&v[0], &v[1], &v[2]);
        if (rc >= 0)
            rc = sis_tri(&v[0], &v[2], &v[3]);
        st = keep;
        st.dirty = 1;                       /* (the caller's state sent again before its next triangle) */
    }
    return rc < 0 ? -1 : 0;
}

void sis_3d_zbuf(uint32_t off, int pitch_bytes)
{
    st.zbase = off & 0x7FFFFFu;
    st.zset = (st.zset & 0x00070000u) | SIS_ZSET_Z16 | ((uint32_t)pitch_bytes & 0x3FFFu);
    st.dirty = 1;
}

void sis_3d_depth(int test, int func, int write)
{
    st.ztest = test, st.zwrite = write;
    st.zset = (st.zset & ~0x00070000u) | ((uint32_t)func & 7u) << 16;
    st.dirty = 1;
}

void sis_3d_blend(int on, int src, int dst)
{
    st.blend = on, st.src = src, st.dst = dst;
    st.dirty = 1;
}

/* The blend register. A destination without alpha reads alpha 0 on this chip (the P3's SISTRI: DST_ALPHA blacked
 * the source out, INV_DST_ALPHA kept the destination whole), where OpenGL takes 1: so DST_ALPHA is sent as ONE,
 * ONE_MINUS_DST_ALPHA as ZERO and SRC_ALPHA_SATURATE (min(As, 1 - Ad) = 0) as ZERO, unless sis_3d_blend_raw */
static uint32_t blend_reg(void)
{
    int s = st.src, d = st.dst;
    if (!st.dst_alpha && !sis_3d_blend_raw) {
        s = s == SIS_BF_DST_ALPHA ? SIS_BF_ONE : s == SIS_BF_INV_DST_ALPHA || s == SIS_BF_SRC_ALPHA_SAT ? SIS_BF_ZERO : s;
        d = d == SIS_BF_DST_ALPHA ? SIS_BF_ONE : d == SIS_BF_INV_DST_ALPHA ? SIS_BF_ZERO : d;
    }
    return ((uint32_t)d & 15u) << 28 | ((uint32_t)s & 15u) << 24;
}

/* The alpha test needs no alpha buffer: the format field says A8, the pitch 0 (the buffer stays off) */
void sis_3d_alpha_test(int on, int func, int ref)
{
    st.atest = on;
    st.aset = SIS_ASET_A8 | ((uint32_t)func & 7u) << 24 | ((uint32_t)ref & 0xFFu) << 16;
    st.dirty = 1;
}

void sis_3d_fog(int on, uint32_t rgb)
{
    st.fog_on = on;
    st.fog = 1u << 24 | (rgb & 0xFFFFFFu);          /* TFOGMD 1: by the vertices' factors */
    st.dirty = 1;
}

void sis_3d_specular(int on) { st.spec = on, st.dirty = 1; }
void sis_3d_dither(int on) { st.dither = on, st.dirty = 1; }
void sis_3d_flat(int on) { st.flat = on; }
void sis_3d_extra_enables(uint32_t bits) { st.extra = (int)bits, st.dirty = 1; }
void sis_3d_tex_written(void) { st.clear_cache = 1, st.dirty = 1; }

void sis_3d_texture(const sis_texture *t)
{
    static const uint32_t wraps_u[3] = { SIS_TEX1_WRAP_U, SIS_TEX1_MIRROR_U, SIS_TEX1_CLAMP_U };
    static const uint32_t wraps_v[3] = { SIS_TEX1_WRAP_V, SIS_TEX1_MIRROR_V, SIS_TEX1_CLAMP_V };
    static const uint32_t envs[3] = { 0u, 2u << 26 | 2u << 24, 4u << 26 | 1u << 24 };
    static const uint32_t chip_min[6] = { 0u, 1u, 2u, 4u, 3u, 5u };     /* (GL's 3 and 4 are the chip's 4 and 3) */
    int n, last;
    st.dirty = 1;
    st.tex_on = t != NULL;
    if (!t)
        return;
    last = t->levels > 0 ? t->levels - 1 : 0;
    st.persp = t->persp;
    /* (the level count as Utah-GLX wrote it whatever the levels: max(log2 w, log2 h)) */
    st.tex1 = (uint32_t)(t->fmt & 0xFF) << 24 | wraps_u[t->wrap_u % 3] | wraps_v[t->wrap_v % 3] |
              (uint32_t)(t->lw > t->lh ? t->lw : t->lh) << 8 | (t->mag_linear ? SIS_TEX1_MAG_LINEAR : 0u) |
              chip_min[t->min_filter % 6];
    st.tex2 = (t->env & SIS_ENV_RAW(0, 0)) ? ((uint32_t)(t->env >> 2) & 0x3Fu) << 26 | ((uint32_t)t->env & 3u) << 24
                                           : envs[t->env % 3];
    st.tex4 = (uint32_t)t->lw << 28 | (uint32_t)t->lh << 24;
    st.border = t->border;
    for (n = 0; n < 10; n++) {             /* (levels past the last repeat it: never read without mipmaps) */
        const int l = n < last ? n : last;
        const uint32_t code = sis_tex_pitch_code(sis_tex_pitch(t, l));
        st.texbase[n] = (t->base + sis_tex_level_offset(t, l)) & 0x7FFFFFu;
        if (n & 1)
            st.texpitch[n / 2] = (st.texpitch[n / 2] & 0x07FF0000u) | code;
        else
            st.texpitch[n / 2] = code << 16;
    }
    st.tw = (float)(1 << t->lw), st.th = (float)(1 << t->lh);
}

static uint32_t enables(void)
{
    uint32_t e = (uint32_t)st.extra;
    if (st.ztest) e |= SIS_EN_ZTEST;
    if (st.zwrite) e |= SIS_EN_ZWRITE;
    if (st.atest) e |= SIS_EN_ATEST;
    if (st.blend) e |= SIS_EN_BLEND;
    if (st.fog_on) e |= SIS_EN_FOG;
    if (st.spec) e |= SIS_EN_SPECULAR;
    if (st.dither) e |= SIS_EN_DITHER;
    if (st.tex_on) {
        e |= SIS_EN_TEXMAP | (sis_3d_tex_cache > 0 ? SIS_EN_TEXCACHE : 0u) | (sis_3d_tex_cache > 1 ? SIS_EN_LARGECACHE : 0u);
        if (st.persp) e |= SIS_EN_TEXPERSP;
    }
    return e;
}

/* The state registers, as Utah-GLX's sis6326DDUpdateState sends them (the texture's first) */
static int emit_regs(void)
{
    int n;
    if (sis_3d_idle_before_state && sis_sync(SIS_WAIT_US) < 0)
        return -1;
    if (st.tex_on) {                        /* (in two parts: without the Turbo Queue the room is 32) */
        if (room(21) < 0)
            return -1;
        sis_wr32(SIS_3D_TEX1, st.tex1 | (st.clear_cache ? SIS_TEX1_CLEAR_CACHE : 0u));
        sis_wr32(SIS_3D_TEX2, st.tex2);
        sis_wr32(SIS_3D_TEX3, 0);
        for (n = 0; n < 10; n++)
            sis_wr32(SIS_3D_TEXBASE(n), st.texbase[n]);
        for (n = 0; n < 5; n++)
            sis_wr32(SIS_3D_TEXPITCH(2 * n), st.texpitch[n]);
        sis_wr32(SIS_3D_TEX4, st.tex4);
        sis_wr32(SIS_3D_TEXBORDER, st.border);
        sis_wr32(SIS_3D_TEXCR, st.texcr);       /* (luminance texels' colour: white unless set) */
        st.clear_cache = 0;
    }
    if (room(11) < 0)
        return -1;
    sis_wr32(SIS_3D_ZSET, st.zset);
    sis_wr32(SIS_3D_ZBASE, st.zbase);
    sis_wr32(SIS_3D_ASET, st.aset);
    sis_wr32(SIS_3D_MISC1, 0);
    sis_wr32(SIS_3D_MISC2, blend_reg());
    sis_wr32(SIS_3D_FOG, st.fog);
    sis_wr32(SIS_3D_ENABLE, enables());
    sis_wr32(SIS_3D_DSET, st.dset);
    sis_wr32(SIS_3D_DBASE, st.dbase);
    sis_wr32(SIS_3D_CLIP_TB, st.clip_tb);
    sis_wr32(SIS_3D_CLIP_LR, st.clip_lr);
    WRITES(st.tex_on ? 32u : 11u);
    st.dirty = 0;
    return 0;
}

static int emit(void)
{
#ifdef MGA_PROF
    const int o = prof_switch(PROF_STRAP);
    const int r = emit_regs();
    prof_back(o);
    return r;
#else
    return emit_regs();
#endif
}

static uint32_t fbits(float f)
{
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

static int tri(const sis_vertex *a, const sis_vertex *b, const sis_vertex *c)
{
    const sis_vertex *v[3];
    float x[3], y[3], area, su[3], sv[3], sw[3];
    uint32_t argb[3], fs[3];
    int s[3], t, i, dir, flat_pos = 0;
    uint32_t prim;
    if (sis_dead || !sis.d3)
        return -1;
    v[0] = a, v[1] = b, v[2] = c;
    for (i = 0; i < 3; i++)
        x[i] = v[i]->x + sis_3d_xy_bias, y[i] = v[i]->y + sis_3d_xy_bias;
    area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
    if (!(area > 0.0f || area < 0.0f))
        return 1;                           /* (no area, or not a number) */
    /* The slots by y, smallest (the top) first; ties keep the slots' order */
    s[0] = 0, s[1] = 1, s[2] = 2;
    if (y[s[1]] < y[s[0]]) t = s[0], s[0] = s[1], s[1] = t;
    if (y[s[2]] < y[s[1]]) t = s[1], s[1] = s[2], s[2] = t;
    if (y[s[1]] < y[s[0]]) t = s[0], s[0] = s[1], s[1] = t;
    {   /* Utah-GLX's direction: right to left when the middle lies on or left of the top-bottom edge */
        const float xt = x[s[0]], xm = x[s[1]], xb = x[s[2]], yt = y[s[0]], ym = y[s[1]], yb = y[s[2]];
        if (xm <= xt && xm <= xb)
            dir = 1;
        else if (xm >= xt && xm >= xb)
            dir = 0;
        else
            dir = xm - (xb + (ym - yb) * (xt - xb) / (yt - yb)) > 0.0f ? 0 : 1;
    }
    for (i = 0; i < 3; i++)
        if (s[i] == 2)
            flat_pos = i;                   /* (flat: vertex c's colour, from wherever c sorted) */
    prim = SIS_PRIM_TRI | SIS_PRIM_FIRE_ARGBC | SIS_PRIM_TOP(s[0]) | SIS_PRIM_MID(s[1]) | SIS_PRIM_BOT(s[2]) |
           (dir ? SIS_PRIM_DIR_RL : 0u) |
           (st.flat ? (flat_pos == 0 ? SIS_PRIM_FLAT_TOP : flat_pos == 1 ? SIS_PRIM_FLAT_MID : SIS_PRIM_FLAT_BOT)
                    : SIS_PRIM_GOURAUD);
    if (st.dirty && emit() < 0)
        return -1;
    {
        /* The attributes as sent. The chip starts each span's attributes from their values at the long edge, at
         * the first pixel in the scan direction, without the step from the edge to that pixel (the P3's SISTRI,
         * 2026-12-11: a model of exactly that reproduced every count of texdiag and tridiag): colour, alpha, fog
         * and V lose dA/dx x (first pixel - edge x), in (-dA/dx, 0] scanning right, [0, dA/dx) scanning left; U
         * (u w with perspective) is low by up to |dU/dx| whichever way the span runs, as if it were taken from the
         * side where it grows (the 80f3fa8 run: SISTRI's random rotations, every tex- count within 1% of that).
         * One triangle can't cancel a sawtooth, so the layer centres it (sis_3d_span_fix): each attribute moved
         * half its x gradient the other way (U raised by half of |dU/dx|), which halves the worst error. With
         * perspective the chip's linear quantities are u w, v w and w, moved the same way. */
        const float e1x = x[1] - x[0], e1y = y[1] - y[0], e2x = x[2] - x[0], e2y = y[2] - y[0];
        const float cA = sis_3d_span_fix ? (dir ? -0.5f : 0.5f) : 0.0f, cU = sis_3d_span_fix ? 0.5f : 0.0f;
        float tu[3], tv[3], tq[3];
#define DDX(a) ((((a)[1] - (a)[0]) * e2y - ((a)[2] - (a)[0]) * e1y) / area)
#define DDY(a) ((e1x * ((a)[2] - (a)[0]) - e2x * ((a)[1] - (a)[0])) / area)
        for (i = 0; i < 3; i++) {
            tu[i] = v[i]->u + sis_3d_uv_bias / (st.tw > 0 ? st.tw : 1), tv[i] = v[i]->v + sis_3d_uv_bias / (st.th > 0 ? st.th : 1);
            tq[i] = v[i]->w;
        }
        if (st.tex_on && (sis_3d_tex_dx != 0.0f || sis_3d_tex_dy != 0.0f)) {   /* (texdiag's offset in pixels) */
            const float dudx = DDX(tu), dudy = DDY(tu), dvdx = DDX(tv), dvdy = DDY(tv);
            for (i = 0; i < 3; i++)
                tu[i] += dudx * sis_3d_tex_dx + dudy * sis_3d_tex_dy, tv[i] += dvdx * sis_3d_tex_dx + dvdy * sis_3d_tex_dy;
        }
        if (st.tex_on && sis_3d_span_fix) {
            if (st.persp) {                 /* (u w, v w and w are what the chip steps) */
                float pu[3], pv[3], dpu, dpv, dq;
                for (i = 0; i < 3; i++)
                    pu[i] = tu[i] * tq[i], pv[i] = tv[i] * tq[i];
                dpu = DDX(pu), dpv = DDX(pv), dq = DDX(tq);
                for (i = 0; i < 3; i++) {
                    const float q = tq[i] + cA * dq;
                    tu[i] = (pu[i] + cU * (dpu < 0 ? -dpu : dpu)) / q, tv[i] = (pv[i] + cA * dpv) / q, tq[i] = q;
                }
            } else {
                const float dudx = DDX(tu), dvdx = DDX(tv);
                for (i = 0; i < 3; i++)
                    tu[i] += cU * (dudx < 0 ? -dudx : dudx), tv[i] += cA * dvdx;
            }
        }
        for (i = 0; i < 3; i++)
            su[i] = tu[i], sv[i] = tv[i], sw[i] = tq[i];
        for (i = 0; i < 3; i++)
            argb[i] = v[i]->argb, fs[i] = v[i]->fs;
        if (sis_3d_span_fix && !st.flat) {  /* (the colour's four bytes and the fog/specular word's, rounded;
                                               flat shading takes c's as it is) */
            int sh, w;
            /* (a byte the same at all three vertices has no gradient: it stays as it is, so it is skipped; the
               fog/specular word only when it is sent. SI6: half of the divisions, Canyon's alpha and specular) */
            for (w = 0; w < (st.fog_on || st.spec ? 2 : 1); w++)
                for (sh = 0; sh < 32; sh += 8) {
                    uint32_t *out = w ? fs : argb;
                    float c[3], dc;
                    for (i = 0; i < 3; i++)
                        c[i] = (float)(((w ? v[i]->fs : v[i]->argb) >> sh) & 255u);
                    if (c[0] == c[1] && c[0] == c[2])
                        continue;
                    dc = DDX(c);
                    for (i = 0; i < 3; i++) {
                        const float a = c[i] + cA * dc + 0.5f;
                        const uint32_t ai = a <= 0 ? 0u : a >= 255 ? 255u : (uint32_t)a;
                        out[i] = (out[i] & ~(255u << sh)) | ai << sh;
                    }
                }
        }
#undef DDX
#undef DDY
    }
    (void)PROF_SWITCH(PROF_SINC);           /* (sis_tri goes back to its caller's stage) */
    if (room(2u + 3u * (4u + (st.fog_on || st.spec ? 1u : 0u) + (st.tex_on ? 3u : 0u))) < 0)
        return -1;
    WRITES(2u + 3u * (4u + (st.fog_on || st.spec ? 1u : 0u) + (st.tex_on ? 3u : 0u)));
    sis_wr32(SIS_3D_PRIMSET, prim);
    for (i = 0; i < 3; i++) {
        const uint32_t base = SIS_3D_VERTEX(i);
        if (st.fog_on || st.spec)
            sis_wr32(base + SIS_3D_V_FS, fs[i]);
        {   /* (Z16 = z x 32768, 15 bits; z = 1 and above wrap, so z is held under 1) */
            float z = v[i]->z * sis_3d_zmul;
            z = z < 0.0f ? 0.0f : z > SIS_3D_Z_MAX ? SIS_3D_Z_MAX : z;
            sis_wr32(base + SIS_3D_V_Z, fbits(z));
        }
        sis_wr32(base + SIS_3D_V_X, fbits(x[i]));
        sis_wr32(base + SIS_3D_V_Y, fbits(y[i]));
        if (st.tex_on) {
            sis_wr32(base + SIS_3D_V_U, fbits(su[i]));
            sis_wr32(base + SIS_3D_V_V, fbits(sv[i]));
            sis_wr32(base + SIS_3D_V_W, fbits(sw[i]));
        }
        sis_wr32(base + SIS_3D_V_ARGB, argb[i]);            /* (vertex c's fires the engine) */
    }
    sis_wr8(SIS_3D_TEND, 0xFF);
    sis_3d_last_primset = prim;
    sis_3d_triangles++;
    if (sis_3d_queue_mode == SIS_QM_SYNC && sis_sync(SIS_WAIT_US) < 0)
        return -1;
    return 0;
}

int sis_tri(const sis_vertex *a, const sis_vertex *b, const sis_vertex *c)
{
#ifdef MGA_PROF
    const int o = prof_switch(PROF_SPLANE);
    const int r = tri(a, b, c);
    prof_back(o);
    return r;
#else
    return tri(a, b, c);
#endif
}
