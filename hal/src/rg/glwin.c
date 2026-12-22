/* glwin.c - a GLOS window the program presents itself, on any device (rg/glwin.h; the windowed-GL plan, W0-W1;
 * GLOS's docs/v1/glwin-api.md, API 2.28). The device's side is a rg_glwin_dev (the Matrox's: mga_glwin.c) and its
 * rg_win_hooks (win_*.c). Cold: no drawing path runs any of it; its strings are in the cold data (RG_COLD_STR) and its
 * few statics in sections of their own (-fdata-sections: after every object's data), its state allocated. */
#include "rg/glwin.h"
#include "mga/sys.h"                    /* (sys_time_us: the present's times) */
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

static char *why_;                      /* the last refusal's reason (allocated: rg_error's is anyone's next) */

/* The cold region's reserve (W5; docs/glwin-w5.md, "Layout"): bytes no code reads, after all other code, so that libGL's
 * cold region ends where main's did before W5 and every program's .data and .bss start where they did (TEXCUBE and T52
 * had 8 bytes before their 512-byte boundary; a program's start moving costs GLQuake A/Bs: the layout alone moves it by
 * 1-3%). W5's two windows (the SiS 6326's, the Permedia 2's) paid for themselves and left this much over (the
 * Radeon window's chip-name copy, the W5 pool's files and the run-once cold code built for size, three unused W0 hook
 * files): the next cold code takes its bytes from here, shrinking it by as much, and the layout check (relinked
 * TEXCUBE, the conformance programs and the five games' etext against main's: ~/bench-archive/layout-tools) says it
 * stayed put. Never below 0: a change that needs more pays for itself. Only DJGPP's libGL keeps it (MGA_COLD_DATA is
 * a section there alone). W3's NVIDIA window (nv_glwin.c, the nv30 back end's sync hook, context.c's line, tnt2.c's
 * name) took all 2,644 and 1,172 bytes more; the ViRGE's apart code built for size paid 9,004 (the owner's choice,
 * 2026-12-22); the ViRGE's truthful answer for MODULATE (env_exact) took 72 (8 of them the 8 bytes that were free: the
 * reserve's section moves in 16-byte steps), and this much is left for W4 and W6, every program's .data and .bss and
 * its etext where w5's are (docs/glwin-w3.md, "Layout"). */
#define RG_COLD_RESERVE 7748
#if defined(MGA_DJGPP) && defined(__GNUC__) && RG_COLD_RESERVE > 0
__attribute__((used)) static const char cold_reserve_[RG_COLD_RESERVE] MGA_COLD_DATA = { 0 };
#endif

static RG_COLD void keep_why(void)
{
    const char *e = rg_error();
    unsigned i;
    if (!why_ && !(why_ = malloc(160)))
        return;
    for (i = 0; i < 159 && e[i]; i++)   /* (no strncpy: a C library function the programs don't link yet) */
        why_[i] = e[i];
    why_[i] = 0;
}

RG_COLD const char *rg_glwin_why(void) { return why_ ? why_ : rg_error(); }

RG_COLD void rg_glwin_refused(const char *instead)
{
    RG_WARN(RG_COLD_STR("DGL-WARN GLWIN no present path (%s): %s"), rg_glwin_why(), instead);
}

RG_COLD void rg_glwin_read(const volatile uint8_t *base, const rg_surface *s, int x, int y, int w, int h, uint8_t *rgba,
                           int stride, void (*yield)(void))
{
    const volatile uint8_t *fb = base + s->off;
    int i, j;
    for (j = 0; j < h; j++, rgba += stride) {
        const int sy = y + j;
        uint8_t *p = rgba;
        if ((j & 15) == 15 && yield)
            yield();
        for (i = 0; i < w; i++, p += 4) {
            const int sx = x + i;
            unsigned r = 0, g = 0, b = 0;
            if (sx >= 0 && sx < s->width && sy >= 0 && sy < s->height) {
                const volatile uint8_t *q = fb + (uint32_t)sy * (uint32_t)s->pitch_bytes +
                                            (uint32_t)sx * (uint32_t)(s->bpp / 8);
                if (s->bpp == 32) {
                    b = q[0], g = q[1], r = q[2];
                } else {
                    const unsigned c = q[0] | (unsigned)q[1] << 8;
                    r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
                    r = (r << 3) | (r >> 2), g = (g << 2) | (g >> 4), b = (b << 3) | (b >> 2);
                }
            }
            p[0] = (uint8_t)r, p[1] = (uint8_t)g, p[2] = (uint8_t)b, p[3] = 255;
        }
    }
}

#if defined(RG_GLOS_CALLS) && defined(GLOS_DRAW_PRESENT_BEGIN)

#if defined(__DJGPP__)
extern char **__crt0_argv;
#define ARGV0 (__crt0_argv && __crt0_argv[0] ? __crt0_argv[0] : NULL)
#else
#define ARGV0 NULL
#endif

/* The 2.28 ABI glwin.c is built for (GLOS main 266e79b3's header: the same structures and numbers as 4feb96b5's and
   468c5497's): a header that moved any of it would stop the build here, not a program at run time. No code. */
_Static_assert(GLOS_DRAW_PRESENT_BEGIN == GLOS_FN(GLOS_AREA_DRAW, 12) &&
               GLOS_DRAW_PRESENT_END == GLOS_FN(GLOS_AREA_DRAW, 13), "DRAW 12 and 13");
_Static_assert(GLOS_MACHINE_GPUWIN == 32, "GLOS_MACHINE_GPUWIN");
_Static_assert(sizeof(struct glos_rect_xywh) == 16 && sizeof(struct glos_present_begin) == 64 &&
               sizeof(struct glos_present_end) == 36, "the present's structures");
_Static_assert(offsetof(struct glos_gpu, gpuwin) == 96 && offsetof(struct glos_gpu, vendor) == 48,
               "DRAW_GPU's 2.28 fields");

/* (W1b) DRAW_GPU's `engine` at the structure's end, after gpuwin (API 2.29: GLOS's branch w1b, c005a57d, until GLOS's
   main has it; its header's definitions checked here, a local one for a 2.28 header): GLOS_GPU_ENGINE_OWNED where
   GLOS leaves the engine the program's between its safe points (its desktop drawn by the CPU while the program holds
   the card for windowed GL). Asked for at its size whatever the header: an older GLOS reads and answers its own size
   only, so the field stays as cleared, 0, and the program keeps W1's window. */
#ifdef GLOS_GPU_ENGINE_OWNED
#define GPU_ENGINE_AT offsetof(struct glos_gpu, engine)
_Static_assert(offsetof(struct glos_gpu, engine) == offsetof(struct glos_gpu, gpuwin) + 4 &&
               offsetof(struct glos_gpu, engine) == 100 && sizeof(struct glos_gpu) == 104 &&
               GLOS_GPU_ENGINE_OWNED == 1, "DRAW_GPU's engine");
#else
#define GLOS_GPU_ENGINE_OWNED 1u
#define GPU_ENGINE_AT 100u
_Static_assert(sizeof(struct glos_gpu) == GPU_ENGINE_AT, "DRAW_GPU's 2.28 size");
#endif
union gpu_ask {                         /* (the request and its answer, the engine field read by offset either way) */
    struct glos_gpu g;
    unsigned char b[GPU_ENGINE_AT + 4];
};

#define ROOM0 256u                      /* rectangles room for from the start: GLOS answers 256 at most (more is
                                           GLOS_E_ROOM whatever the room), so ROOM's retry is only a safety net */

/* Lines said once an open (after END: never inside a present) */
#define SAID_COPY  1u
#define SAID_FENCE 2u
#define SAID_BEGIN 4u
#define SAID_END   8u
#define SAID_ROOM  16u
#define SAID_LOCK  32u
#define SAID_NOGPU 64u

/* DRAW_GPU_UNLOCK with EBX 1: the app's DRAW_GPU hold given back for good (the engine and registers unmapped, its
   blocks freed, the card free for another app; DRAW_GPU again is a fresh open); EBX 0 is the lock's unlock. GLOS's
   header names it from 2.28 on main (266e79b3); 468c5497's didn't yet. */
#ifndef GLOS_GPU_RELEASE
#define GLOS_GPU_RELEASE 1u
#endif
_Static_assert(GLOS_GPU_RELEASE == 1, "GLOS_GPU_RELEASE");

/* The pre-flight's answer (pre_): 0 not asked; PRE_OK (g_ holds what DRAW_GPU gave); PRE_SOFT (why_); PRE_NOAPP;
   PRE_CHIP (why_): pre_dev_'s chip() refused DRAW_GPU's card, a refusal that device's alone (W2: the Matrox's opt-in
   pre-flight on a Radeon's desktop, DGL_GLWIN=present set, mustn't cost the Radeon its window), so another device's
   pre-flight starts again */
#define PRE_OK    1
#define PRE_SOFT  2
#define PRE_NOAPP 3
#define PRE_CHIP  4
static int pre_;
static const rg_glwin_dev *pre_dev_;

static struct glw {
    const rg_glwin_dev *d;
    volatile struct glos_gpu_share *share;
    rg_screen scr;                      /* the screen as DRAW_GPU described it */
    int bpp;
    uint32_t vram;
    int owned;                          /* (W1b) DRAW_GPU's engine OWNED */
    glos_handle window;                 /* (0: the pre-flight's alone, no window yet) */
    int full;
    rg_glwin_blocks b;
    unsigned blocks[4], nblocks;
    unsigned gen;                       /* the generation whose rectangles `rects` holds (0: none: GLOS writes them) */
    struct glos_rect_xywh *rects;       /* room of them: first[], or a grown buffer */
    unsigned room;
    rg_glwin_stats st;
    unsigned said;
    struct glos_rect_xywh first[ROOM0];
} *g_;

/* The program's name: its app's and its window's (DGL_TITLE, else its file's name without the path or extension). */
static RG_COLD void name_of(char *out, unsigned n)
{
    const char *name = ARGV0 ? ARGV0 : RG_COLD_STR("DOS-GL"), *e;
    unsigned i;
    if ((e = getenv(RG_COLD_STR("DGL_TITLE"))) != NULL && *e)
        name = e;
    else
        for (e = name; *e; e++)
            if (*e == '\\' || *e == '/' || *e == ':')
                name = e + 1;
    for (i = 0; i + 1 < n && name[i] && name[i] != '.'; i++)
        out[i] = name[i];
    out[i] = 0;
}

/* (W5) DRAW_VRAM's op for a block the card's 2D engine and display reach (API 2.44: below 4 MB on the SiS 6326, op 0's
   placement on other cards; a GLOS before 2.44 refuses it, GLOS_E_ARGUMENT); GLOS's header's where it has it */
#ifndef GLOS_VRAM_OP_SCREEN
#define GLOS_VRAM_OP_SCREEN 2u
#endif

/* A block of least..most bytes; end not 0: asked for with op SCREEN (op 0 where GLOS refuses that op as an argument),
   its first least bytes below end, else -2 with the reason set (the block given back with the rest by drop) */
static RG_COLD int block(uint32_t least, uint32_t most, uint32_t end, uint32_t *off, uint32_t *bytes)
{
    struct glos_vram v;
    unsigned op = end ? GLOS_VRAM_OP_SCREEN : 0u;
    int r;
    if (g_->nblocks == sizeof g_->blocks / sizeof g_->blocks[0])
        return -1;
    do {
        memset(&v, 0, sizeof v);
        v.size = sizeof v;
        v.op = op;
        v.least = least, v.most = most, v.align = 4096;
        r = rg_glos_call(GLOS_DRAW_VRAM, &v);
    } while (r == GLOS_E_ARGUMENT && op && !(op = 0));
    if (r != 0)
        return -1;
    g_->blocks[g_->nblocks++] = v.offset;
    *off = v.offset;
    if (bytes)
        *bytes = v.bytes;
    if (end && (v.offset >= end || least > end - v.offset)) {
        rg_set_error(RG_COLD_STR("GLOS lent a buffer at %lx, past %lx (GLOS_VRAM_OP_SCREEN: API 2.44)"),
                     (unsigned long)v.offset, (unsigned long)end);
        return -2;
    }
    return 0;
}

/* Everything given back but the app and the lock: the blocks, the window, the state, the pre-flight's answer. */
static RG_COLD void drop(void)
{
    struct glos_vram v;
    struct glos_close c;
    pre_ = 0;
    if (!g_)
        return;
    while (g_->nblocks) {
        memset(&v, 0, sizeof v);
        v.size = sizeof v;
        v.op = 1;
        v.offset = g_->blocks[--g_->nblocks];
        rg_glos_call(GLOS_DRAW_VRAM, &v);
    }
    if (g_->window) {
        c.size = sizeof c;
        c.handle = g_->window;
        rg_glos_call(GLOS_CORE_CLOSE, &c);
    }
    if (g_->rects != g_->first)
        free(g_->rects);
    free(g_);
    g_ = NULL;
}

/* (a refusal: what was made given back, the reason kept, the answer kept for window_ok) */
static RG_COLD int soft(void)
{
    keep_why();
    drop();
    pre_ = PRE_SOFT;
    return RG_GLWIN_SOFT;
}

/* ... after DRAW_GPU said yes: the card given back too (GLOS_GPU_RELEASE), so the program doesn't keep it for
   nothing while it draws in the software window or the compositor's */
static RG_COLD int soft_release(void)
{
    soft();
    rg_glos_call(GLOS_DRAW_GPU_UNLOCK, (void *)(uintptr_t)GLOS_GPU_RELEASE);
    return RG_GLWIN_SOFT;
}

/* The rectangles' buffer for n (GLOS_E_ROOM said how many), with some to spare. */
static RG_COLD int grow(unsigned n)
{
    struct glos_rect_xywh *p;
    if (n <= g_->room || n > 4096 || !(p = malloc((n + 8) * sizeof *p)))
        return -1;                      /* (n within the room: GLOS's ROOM for what fitted, not looped on) */
    if (g_->rects != g_->first)
        free(g_->rects);
    g_->rects = p;
    g_->room = n + 8;
    return 0;
}

static RG_COLD void screen_of(rg_screen *s, unsigned off, unsigned pitch, int w, int h, const struct glos_format *f)
{
    memset(s, 0, sizeof *s);
    s->off = off;
    s->pitch_bytes = (int)pitch;
    s->width = w;
    s->height = h;
    s->bpp = f->bpp;
    s->rpos = f->rpos, s->rsize = f->rsize, s->gpos = f->gpos, s->gsize = f->gsize, s->bpos = f->bpos,
    s->bsize = f->bsize;
}

/* One present of the finished frame in s (glwin.h's order), the engine the program's. Between BEGIN and END: the
   device's copies and fence alone; what went wrong is said after END. END is called whatever BEGIN said: after
   OBSCURED, GLOS_E_ROOM (once retried), GLOS_E_REFUSED (BEGIN never waits: the desktop mid-turn, GLOS on the screen,
   another present open; tried again next frame, counted, not said) or any other refused BEGIN it is outside a
   present, naming the front block for GLOS to fill the window from (every card's fallback). first: the open's, whose
   drain is the fence (the device's sync runs the user's on_sync, and GL isn't set up until the open returns). The
   device's swap ends quiet (RG_GPU_QUIET, as mga.c's), so GLOS's desktop needn't wait for the next frame's safe
   point to have the engine. */
static RG_COLD void present(const rg_surface *s, int first)
{
    struct glw *g = g_;
    const rg_win_hooks *h = g->d->dev->win;
    struct glos_present_begin b;
    struct glos_present_end e;
    rg_screen scr;
    unsigned i = 0, n, gen_end = 0;
    int r, tries, refused = 0, copy_err = 0, fence_err = 0, moved = 0;
    uint32_t t0 = sys_time_us(), t1, t2, t3 = 0, t4 = 0, t5;    /* (the times: no GLOS call, no line) */
    if ((first ? h->present_fence() : g->d->dev->sync()) != 0)  /* the frame finished: nothing in flight at BEGIN */
        g->st.drain_errors++;
    t1 = sys_time_us();
    for (tries = 0;; tries++) {
        memset(&b, 0, sizeof b);
        b.size = sizeof b;
        b.handle = g->window;
        b.gen = g->gen;
        b.rects = RG_GLOS_DS(g->rects);
        b.room = g->room;
        r = rg_glos_call(GLOS_DRAW_PRESENT_BEGIN, &b);
        if (r != GLOS_E_ROOM || tries)
            break;
        g->gen = 0;                     /* (nothing was written: no generation's rectangles held) */
        if (grow(b.n_rects) != 0)
            break;
        g->st.room_grown++;
    }
    t2 = sys_time_us();
    if (r == GLOS_E_REFUSED)            /* (no present open, as OBSCURED: the rectangles held stay the generation's) */
        g->st.refused++;
    else if (r != 0) {                  /* (no present open: END names the front, GLOS fills the window from it) */
        refused = r;
        g->gen = 0;
        gen_end = r == GLOS_E_ROOM ? b.gen : 0;     /* (ROOM: BEGIN's; refused outright: 0) */
        if (r == GLOS_E_ROOM)
            g->st.room_end++;
        else if (r == GLOS_E_NO_GPU)
            g->st.no_gpu++;             /* (gpuwin 0 since the open: the screen's format changed, GLOS converts) */
        else
            g->st.begin_errors++;
    } else if (b.flags & GLOS_PRESENT_OBSCURED) {
        g->st.obscured++;               /* nothing shows: no copies, no present open; END names the front */
        g->gen = 0;                     /* (an OBSCURED generation gives no rectangles: never SAME) */
        gen_end = b.gen;
    } else {
        gen_end = b.gen;
        if (b.flags & GLOS_PRESENT_SAME)
            g->st.same++;               /* (the rectangles held are the generation's) */
        else
            g->gen = b.gen;
        if (b.flags & GLOS_PRESENT_AGAIN)
            g->st.again++;              /* (every present copies the whole frame) */
        g->st.presents++;
        n = b.n_rects < g->room ? b.n_rects : g->room;
        screen_of(&scr, b.surf_offset, b.surf_pitch, b.surf_w, b.surf_h, &b.surf_format);
        if (rg_lock.on && (!*rg_lock.held || *rg_lock.lost != rg_lock.seen)) {
            moved = 1;                  /* the engine not the program's after BEGIN: no copies (no GLOS call here) */
            g->gen = 0;
        } else {
            for (i = 0; i < n; i++) {
                const struct glos_rect_xywh *q = &g->rects[i];
                if ((copy_err = h->present_copy(s, &scr, q->x - b.origin_x, q->y - b.origin_y, q->w, q->h, q->x,
                                                q->y)) != 0)
                    break;
            }
            g->st.rects += i;
            t3 = sys_time_us();
            if (i && h->present_fence() != 0)
                fence_err = 1;
            t4 = sys_time_us();
        }
    }
    memset(&e, 0, sizeof e);
    e.size = sizeof e;
    e.handle = g->window;
    e.gen = gen_end;
    e.front_offset = s->off;            /* the window's pixels from now on (its exposes' source) */
    e.front_pitch = (unsigned)s->pitch_bytes;
    r = rg_glos_call(GLOS_DRAW_PRESENT_END, &e);
    /* (no present open from here) */
    t5 = sys_time_us();
    g->st.timed++;
    g->st.us_drain += t1 - t0;
    g->st.us_begin += t2 - t1;
    if (t4) {                           /* (copies queued and fenced) */
        g->st.us_copy += t3 - t2;
        g->st.us_fence += t4 - t3;
    }
    g->st.us_end += t5 - (t4 ? t4 : t2);
    g->st.us_total += t5 - t0;
    if (t5 - t0 > g->st.us_max)
        g->st.us_max = t5 - t0;
    if (r != 0) {
        g->st.end_errors++;
        if (!(g->said & SAID_END))
            RG_WARN(RG_COLD_STR("DGL-WARN GLWIN DRAW_PRESENT_END: error %d"), r);
        g->said |= SAID_END;
    }
    if (refused == GLOS_E_ROOM) {
        if (!(g->said & SAID_ROOM))
            RG_WARN(RG_COLD_STR("DGL-WARN GLWIN %u rectangles, room for %u: GLOS fills the window from the front"),
                    b.n_rects, g->room);
        g->said |= SAID_ROOM;
    } else if (refused == GLOS_E_NO_GPU) {
        if (!(g->said & SAID_NOGPU))
            RG_WARN(RG_COLD_STR("DGL-WARN GLWIN no presents now (the desktop's format changed): GLOS fills the window"
                                " from the front"));
        g->said |= SAID_NOGPU;
    } else if (refused) {
        if (!(g->said & SAID_BEGIN))
            RG_WARN(RG_COLD_STR("DGL-WARN GLWIN DRAW_PRESENT_BEGIN: error %d (GLOS fills the window from the front)"),
                    refused);
        g->said |= SAID_BEGIN;
    }
    if (copy_err) {
        g->st.copy_errors++;
        g->gen = 0;
        if (!(g->said & SAID_COPY))
            RG_WARN(RG_COLD_STR("DGL-WARN GLWIN the 2D copy refused the screen (%d: %u bits, offset %lx, pitch %d)"),
                    copy_err, scr.bpp, (unsigned long)scr.off, scr.pitch_bytes);
        g->said |= SAID_COPY;
    }
    if (fence_err) {
        g->st.fence_errors++;
        if (!(g->said & SAID_FENCE))
            RG_WARN(RG_COLD_STR("DGL-WARN GLWIN the copies not done within %u ms"), RG_PRESENT_FENCE_US / 1000u);
        g->said |= SAID_FENCE;
    }
    if (moved) {
        g->st.lock_moved++;
        if (!(g->said & SAID_LOCK))
            RG_WARN(RG_COLD_STR("DGL-WARN GLWIN the GPU lock moved in DRAW_PRESENT_BEGIN: that frame not copied"));
        g->said |= SAID_LOCK;
    }
}

RG_COLD int rg_glwin_preflight(const rg_glwin_dev *d, int *bpp)
{
    struct glos_version v;
    struct glos_init in;
    union gpu_ask ga;
    struct glos_gpu *const gp = &ga.g;
    unsigned engine;
    volatile struct glos_gpu_share *sh;
    rg_glwin_gpu gg;
    rg_screen scr;
    rg_surface s;
    char name[32];
    int r;
    if (pre_ == PRE_OK && g_) {
        if (g_->d != d) {               /* (another device's present path: not this one's) */
            rg_set_error(RG_COLD_STR("the present path is the %s device's"), g_->d->dev->name);
            return RG_GLWIN_SOFT;
        }
        *bpp = g_->bpp;
        return 0;
    }
    if (pre_ == PRE_SOFT || (pre_ == PRE_CHIP && pre_dev_ == d))
        return RG_GLWIN_SOFT;
    if (pre_ == PRE_NOAPP)
        return 1;
    /* GLOS says so: GPUWIN (rg_glos_caps first: it finds GLOS's entry, 0 without one), and DRAW 12 and 13 in
       VERSION's list (its minor version says nothing of them) */
    if (!(rg_glos_caps() & GLOS_MACHINE_GPUWIN)) {
        rg_set_error(RG_COLD_STR("GLOS offers no app-presented windows here (no GLOS_MACHINE_GPUWIN)"));
        return soft();
    }
    memset(&v, 0, sizeof v);
    v.size = sizeof v;
    if ((r = rg_glos_call(GLOS_CORE_VERSION, &v)) != 0 || v.major != GLOS_MAJOR || !(v.machine & GLOS_MACHINE_GPUWIN)
        || !GLOS_HAS(&v, GLOS_DRAW_PRESENT_BEGIN) || !GLOS_HAS(&v, GLOS_DRAW_PRESENT_END)) {
        rg_set_error(RG_COLD_STR("GLOS offers no app-presented windows here (GPUWIN %s, DRAW_PRESENT %s)"),
                     !r && (v.machine & GLOS_MACHINE_GPUWIN) ? RG_COLD_STR("set") : RG_COLD_STR("clear"),
                     !r && GLOS_HAS(&v, GLOS_DRAW_PRESENT_BEGIN) ? RG_COLD_STR("listed") : RG_COLD_STR("not listed"));
        return soft();
    }
    name_of(name, sizeof name);
    memset(&in, 0, sizeof in);
    in.size = sizeof in;
    in.major = GLOS_MAJOR, in.minor = GLOS_MINOR;
    memcpy(in.name, name, sizeof name < sizeof in.name ? sizeof name : sizeof in.name);
    in.name[sizeof in.name - 1] = 0;
    r = rg_glos_call(GLOS_CORE_INIT, &in);
    if (r && !(r == GLOS_E_INIT && in.why == GLOS_WHY_ALREADY)) {
        pre_ = PRE_NOAPP;               /* not to be an app (a session's, a child's): the screen, as on DOS */
        return 1;
    }
    /* The card: its registers, the program's blocks' view, the lock's page and the screen (API 2.28's size). */
    memset(&ga, 0, sizeof ga);
    gp->size = GPU_ENGINE_AT + 4;       /* (2.28's fields and W1b's engine) */
    gp->gpuwin = 1;                     /* (the present path asked for, as libglos's glos_gpu_present: an app passing 0,
                                           the Matrox compositor's, gets the engine alone and never claims the card) */
    if ((r = rg_glos_call(GLOS_DRAW_GPU, gp)) != 0) {
        if (r == GLOS_E_NO_GPU)
            rg_set_error(RG_COLD_STR("DRAW_GPU: GLOS_E_NO_GPU (another app holds the card's engine, or none here)"));
        else
            rg_set_error(RG_COLD_STR("DRAW_GPU: error %d"), r);
        return soft();
    }
    if (!gp->gpuwin) {
        rg_set_error(RG_COLD_STR("DRAW_GPU: no present for this app (gpuwin 0)"));
        return soft_release();
    }
    screen_of(&scr, gp->surf_offset, gp->surf_pitch, gp->surf_w, gp->surf_h, &gp->surf_format);
    memset(&s, 0, sizeof s);
    s.bpp = (int)scr.bpp, s.width = s.height = 1;
    if (rg_present_format(&s, &scr) != 0) {
        rg_set_error(RG_COLD_STR("the desktop is %u bits (R %u/%u G %u/%u B %u/%u): presents are 565 or x888"),
                     scr.bpp, scr.rpos, scr.rsize, scr.gpos, scr.gsize, scr.bpos, scr.bsize);
        return soft_release();
    }
    memset(&gg, 0, sizeof gg);
    gg.vendor = gp->vendor, gg.device = gp->device, gg.revision = gp->revision;
    gg.vram = gp->vram, gg.fb_phys = gp->fb_phys, gg.regs_phys = gp->regs_phys, gg.regs2_phys = gp->regs2_phys;
    gg.option = gp->option, gg.subsys = gp->subsys;
    gg.regs = rg_glos_ptr(gp->regs);
    gg.regs_bytes = gp->regs_bytes;
    gg.regs2 = gp->regs2 ? rg_glos_ptr(gp->regs2) : NULL;
    gg.regs2_bytes = gp->regs2_bytes;
    gg.base = rg_glos_ptr(gp->base);
    memcpy(&engine, ga.b + GPU_ENGINE_AT, sizeof engine);
    gg.owned = engine == GLOS_GPU_ENGINE_OWNED;
    sh = rg_glos_ptr(gp->share);
    if (!gg.regs || !gg.base || !sh || (gp->regs2 && !gg.regs2)) {
        rg_set_error(RG_COLD_STR("near pointers unavailable"));
        return soft_release();
    }
    gg.scr = scr;
    if (d->chip(&gg, (int)scr.bpp) != 0) {
        soft_release();                 /* (the device's reason) */
        pre_ = PRE_CHIP;                /* (... and its alone) */
        pre_dev_ = d;
        return RG_GLWIN_SOFT;
    }
    if (!(g_ = calloc(1, sizeof *g_))) {
        rg_set_error(RG_COLD_STR("no memory"));
        return soft_release();
    }
    g_->d = d;
    g_->share = sh;
    g_->scr = scr;
    g_->bpp = (int)scr.bpp;
    g_->vram = gp->vram;
    g_->owned = gg.owned;
    g_->rects = g_->first;
    g_->room = ROOM0;
    pre_ = PRE_OK;
    *bpp = g_->bpp;
    return 0;
}

RG_COLD int rg_glwin_open(const rg_glwin_dev *d, const rg_open *o, rg_opened *out)
{
    struct glos_win_create w;
    rg_glwin_layout l;
    rg_surface s;
    char name[32];
    int r, bpp;
    uint32_t colour, hb = 0;
    if (g_ && g_->window)
        rg_glwin_close(1);              /* (a window not closed: a second open's) */
    if ((r = rg_glwin_preflight(d, &bpp)) != 0)
        return r;
    if (o->width < 1 || o->height < 1 || o->width > 4096 || o->height > 4096) {
        rg_set_error(RG_COLD_STR("no %dx%d window"), o->width, o->height);
        return -1;
    }
    memset(&l, 0, sizeof l);
    if (d->layout(o, bpp, &l) != 0)
        return soft_release();          /* (the device's reason) */
    if (o->color_bits > bpp)
        RG_WARN(RG_COLD_STR("DGL-WARN asked a %dx%dx%d window: given %dx%dx%d (the desktop's)"), o->width, o->height,
                o->color_bits, o->width, o->height, bpp);
    if (l.pitch_px < o->width) {
        rg_set_error(RG_COLD_STR("rows of %d pixels for a %d-pixel window"), l.pitch_px, o->width);
        return soft_release();
    }
    /* The window: the context's size, where GLOS likes, titled with the program's name. */
    name_of(name, sizeof name);
    memset(&w, 0, sizeof w);
    w.size = sizeof w;
    w.kind = GLOS_WK_NORMAL;
    w.w = o->width;
    w.h = o->height;
    memcpy(w.title, name, sizeof name < sizeof w.title ? sizeof name : sizeof w.title);
    w.title[sizeof w.title - 1] = 0;
    g_->full = rg_glos_full(o->glos_flags, o->width, o->height);
    if ((r = rg_glos_win_create(&w, o->glos_flags, &g_->full)) != 0) {
        drop();
        rg_set_error(RG_COLD_STR("GLOS made no %dx%d window (error %d)"), o->width, o->height, r);
        return -1;
    }
    g_->window = w.handle;
    /* Its buffers in the screen's format, each a block of its own, and the texture heap. */
    g_->b.width = o->width;
    g_->b.height = o->height;
    g_->b.bpp = bpp;
    g_->b.pitch_px = l.pitch_px;
    g_->b.vram = g_->vram;
    g_->b.owned = g_->owned;
    colour = (uint32_t)l.pitch_px * (uint32_t)o->height * (uint32_t)(bpp / 8);
    if ((r = block(colour, 0, l.screen_end, &g_->b.front_off, NULL)) != 0
        || (o->double_buffer && (r = block(colour, 0, l.screen_end, &g_->b.back_off, NULL)) != 0)
        || (l.depth_bytes && (r = block((uint32_t)l.pitch_px * (uint32_t)o->height * (uint32_t)l.depth_bytes, 0,
                                        l.screen_end, &g_->b.z_off, NULL)) != 0)
        || (r = block(l.heap_least, l.heap_most, 0, &g_->b.heap_off, &hb)) != 0) {
        if (r != -2)                    /* (-2: past the device's screen_end, block's reason) */
            rg_set_error(RG_COLD_STR("no VRAM for a %dx%dx%d window's buffers and texture heap"), o->width, o->height,
                         bpp);
        return soft_release();
    }
    if (!o->double_buffer)
        g_->b.back_off = g_->b.front_off;
    g_->b.heap_end = g_->b.heap_off + hb;
    /* The engine: GLOS's lock for any device, the device's resync when someone else had it; the device's setup. */
    rg_gpu_attach(&g_->share->held, &g_->share->lost, &g_->share->quiet, g_->share,
                  g_->owned && d->resync_owned ? d->resync_owned : d->dev->win->resync);
    rg_lock.on = 1;
    memset(out, 0, sizeof *out);
    if (d->attach(&g_->b, o, out) != 0) {
        keep_why();
        d->dev->close();                /* (the device's close gives glwin's part and the lock back) */
        rg_glos_call(GLOS_DRAW_GPU_UNLOCK, (void *)(uintptr_t)GLOS_GPU_RELEASE);
        pre_ = PRE_SOFT;
        return RG_GLWIN_SOFT;
    }
    /* Its copy must reach this screen: format and alignment (an empty rectangle: the checks alone, no copy). */
    if (d->dev->surface(RG_SURF_FRONT, &s) != 0 || (r = d->dev->win->present_copy(&s, &g_->scr, 0, 0, 0, 0, 0, 0))) {
        rg_set_error(RG_COLD_STR("the %s device's 2D copy can't take this screen (%d: %u bits, offset %lx, pitch %d)"),
                     d->dev->name, r, g_->scr.bpp, (unsigned long)g_->scr.off, g_->scr.pitch_bytes);
        keep_why();
        d->dev->close();
        rg_glos_call(GLOS_DRAW_GPU_UNLOCK, (void *)(uintptr_t)GLOS_GPU_RELEASE);
        pre_ = PRE_SOFT;
        return RG_GLWIN_SOFT;
    }
    if (!(o->glos_flags & RG_GLOS_HIDDEN)) {    /* (hidden: the program shows it, or it is embedded) */
        struct glos_win_show v;
        v.size = sizeof v;
        v.handle = g_->window;
        v.state = g_->full ? GLOS_WS_FULL : GLOS_WS_NORMAL;
        v.flags = 0;
        rg_glos_call(GLOS_WIN_SHOW, &v);
    }
    RG_GPU_ENTER();
    present(&s, 1);                     /* (the cleared frame: GLOS has a front block for exposes from the start) */
    RG_GPU_QUIET();
    out->window = g_->window;
    out->fit = RG_COLD_STR("window");
    out->display_width = o->width;
    out->display_height = o->height;
    RG_ERR(RG_COLD_STR("DGL-GLWIN %dx%dx%d engine=%s pitch=%d front=%lx back=%lx z=%lx heap=%lx..%lx screen=%lx/%d"),
            o->width, o->height, bpp, g_->owned ? RG_COLD_STR("owned") : RG_COLD_STR("shared"), l.pitch_px, (unsigned long)g_->b.front_off, (unsigned long)g_->b.back_off,
            (unsigned long)g_->b.z_off, (unsigned long)g_->b.heap_off, (unsigned long)g_->b.heap_end,
            (unsigned long)g_->scr.off, g_->scr.pitch_bytes);
    return 0;
}

RG_COLD int rg_glwin_on(void) { return g_ && g_->window; }

RG_COLD void rg_glwin_present(const rg_surface *finished)
{
    if (!g_ || !g_->window)
        return;
    RG_GPU_ENTER();                     /* the engine the program's, resynchronised if someone else had it (lost) */
    present(finished, 0);
}

RG_COLD void rg_glwin_close(int unlock)
{
    if (g_ && g_->window) {
        if (rg_lock.on && *rg_lock.held)
            g_->d->dev->win->present_fence();   /* (the engine idle before its blocks go) */
        /* (always said, once a window, each line under the 160 characters at which GLOS splits an app's lines) */
        const rg_glwin_stats *t = &g_->st;
        const unsigned long n = t->timed ? t->timed : 1;
        RG_ERR(RG_COLD_STR("DGL-GLWIN presents=%lu obscured=%lu refused=%lu again=%lu same=%lu rects=%lu room=%lu/%lu "
                           "no_gpu=%lu lock_moved=%lu errors=%lu/%lu/%lu/%lu/%lu"), t->presents, t->obscured,
               t->refused, t->again, t->same, t->rects, t->room_grown, t->room_end, t->no_gpu, t->lock_moved,
               t->copy_errors, t->fence_errors, t->begin_errors, t->end_errors, t->drain_errors);
        RG_ERR(RG_COLD_STR("DGL-GLWIN us a present: drain %lu begin %lu copies %lu fence %lu end %lu; longest %lu; "
                           "%lu ms in %lu"), t->us_drain / n, t->us_begin / n, t->us_copy / n, t->us_fence / n,
               t->us_end / n, t->us_max, t->us_total / 1000u, t->timed);
    }
    drop();
    if (unlock && rg_lock.on) {
        rg_lock.on = 0;
        rg_glos_call(GLOS_DRAW_GPU_UNLOCK, 0);
    }
}

RG_COLD void rg_glwin_get_stats(rg_glwin_stats *s)
{
    if (g_)
        *s = g_->st;
    else
        memset(s, 0, sizeof *s);
}

#if defined(GLOS_STAT_PCI)
#define LIST_ROOM 64u                   /* PCI functions taken from GLOS's list (athlon64 has 30) */

RG_COLD int rg_glwin_pci_find(int (*match)(const rg_glwin_pci *p), rg_glwin_pci *out, int *err)
{
    struct glos_sys_pci list[LIST_ROOM];
    struct glos_sys_stat q;
    const unsigned char *p = (const unsigned char *)list;
    uint32_t at = 0, size;
    unsigned i;
    int r;
    if (!rg_glos_caps())                /* (no GLOS: no call) */
        return -1;
    memset(list, 0, sizeof list);
    memset(&q, 0, sizeof q);
    q.size = sizeof q;
    q.kind = GLOS_STAT_PCI;
    q.buffer = RG_GLOS_DS(list);
    q.room = sizeof list;
    if ((r = rg_glos_call(GLOS_SYS_STAT, &q)) != 0 && r != GLOS_E_ROOM) {
        *err = r;                       /* (GLOS_E_ROOM: the whole records that fitted, read below) */
        return -1;
    }
    for (i = 0; i < q.count && at + sizeof size <= q.length && at + sizeof size <= sizeof list; i++, at += size) {
        struct glos_sys_pci e;
        memcpy(&size, p + at, sizeof size);
        if (size < sizeof e || at + size > q.length || at + size > sizeof list)
            break;
        memcpy(&e, p + at, sizeof e);
        out->bus = e.bus, out->dev = e.dev, out->fn = e.fn;
        out->vendor = e.vendor, out->device = e.device, out->class_code = e.class_code, out->subclass = e.subclass;
        if (e.class_code == 3 && match(out))
            return 0;
    }
    return 1;
}
#else
RG_COLD int rg_glwin_pci_find(int (*match)(const rg_glwin_pci *p), rg_glwin_pci *out, int *err)
{
    (void)match, (void)out, (void)err;
    return -1;
}
#endif

#else   /* no GLOS here (the rig, the host), or GLOS's header before 2.28 */

RG_COLD int rg_glwin_preflight(const rg_glwin_dev *d, int *bpp)
{
    (void)d, (void)bpp;
    rg_set_error(RG_COLD_STR("built without GLOS 2.28's present (DRAW_PRESENT_BEGIN)"));
    keep_why();
    return RG_GLWIN_SOFT;
}
RG_COLD int rg_glwin_open(const rg_glwin_dev *d, const rg_open *o, rg_opened *out)
{
    int bpp;
    (void)o, (void)out;
    return rg_glwin_preflight(d, &bpp);
}
RG_COLD int rg_glwin_on(void) { return 0; }
RG_COLD void rg_glwin_present(const rg_surface *finished) { (void)finished; }
RG_COLD void rg_glwin_close(int unlock) { (void)unlock; }
RG_COLD void rg_glwin_get_stats(rg_glwin_stats *s) { memset(s, 0, sizeof *s); }
RG_COLD int rg_glwin_pci_find(int (*match)(const rg_glwin_pci *p), rg_glwin_pci *out, int *err)
{
    (void)match, (void)out, (void)err;
    return -1;
}

#endif
