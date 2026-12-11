/* cpurate.c - CPURATE: see cpurate.h. */
#include "cpurate.h"
#include "mga/fp.h"
#include "mga/x87math.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The reference machine's rates (100). PROVISIONAL until the owner's Ryzen 9 run of CPURATE.EXE replaces them: an
 * estimate set at about 2.5 times the Athlon 64 X2 5200+'s front and pixel rates and 3 times its memory copy. */
#define REF_FRONT 60000000.0
#define REF_PIXEL 900000000.0
#define REF_MEM   20000000.0
#define REF_PROVISIONAL 1

#define NV 1024                                 /* the vertex batch */
#define WIN_US 40000u                           /* a window: 40 ms of repeats */
#define WINDOWS 3
#define SPAN_W 320
#define SPAN_H 240
#define COPY_BYTES (1024u * 1024u)
#define GUARD 5.25f

typedef struct { float pos[4], col[4], tex[2]; } vin;
typedef struct { float x, y, z, rhw; uint32_t bgra; float u0, v0; } wvtx;

/* (all of it allocated for the measure and freed after: no static room in the library, its layout untouched) */
typedef struct {
    vin V[NV];
    wvtx W[NV];
    float CX[NV], CY[NV], CZ[NV], CW[NV];
    unsigned OC[NV];
    int32_t X16[NV], Y16[NV], FU[NV], FV[NV];
    uint16_t texb[64 * 64];
    uint16_t span[SPAN_W * SPAN_H];
    unsigned char copy_a[COPY_BYTES], copy_b[COPY_BYTES];
} work_t;
static work_t *B;
#define V B->V
#define W B->W
#define CX B->CX
#define CY B->CY
#define CZ B->CZ
#define CW B->CW
#define OC B->OC
#define X16 B->X16
#define Y16 B->Y16
#define FU B->FU
#define FV B->FV
#define texb B->texb
#define span B->span
#define copy_a B->copy_a
#define copy_b B->copy_b
static volatile uint32_t sink;

static void make_data(void)
{
    unsigned i, seed = 1;
    for (i = 0; i < NV; i++) {
#define RND(n) ((((seed = seed * 1103515245u + 12345u) >> 16)) % (n))
        V[i].pos[0] = (float)((int)RND(2000) - 1000) * 0.1f;
        V[i].pos[1] = (float)((int)RND(1500) - 750) * 0.1f;
        V[i].pos[2] = -(float)(RND(1500) + 150);
        V[i].pos[3] = 1.0f;
        V[i].col[0] = V[i].col[1] = V[i].col[2] = V[i].col[3] = 1.0f;
        V[i].tex[0] = (float)RND(4000) * 0.01f;
        V[i].tex[1] = (float)RND(4000) * 0.01f;
    }
    for (i = 0; i < 64 * 64; i++)
        texb[i] = (uint16_t)(i * 2654435761u >> 16);
    for (i = 0; i < COPY_BYTES; i++)
        copy_a[i] = (unsigned char)i;
#undef RND
}

/* One batch through the fast path's arithmetic (vfloor's "full"): the transform, clip codes, projection with the
 * viewport, the card's vertex and the texture coordinates' floors. */
static void front_batch(void)
{
    static const float m[16] = { 1.2f, 0, 0, 0, 0, 1.6f, 0, 0, 0, 0, -1.002f, -1, 0, 0, -8.0f, 0 };
    static volatile double sx = 320.0, ox = 320.0, sy = -240.0, oy = 240.0, sz = 0.5, oz = 0.5;
    const double ksx = sx, kox = ox, ksy = sy, koy = oy, ksz = sz, koz = oz;
    int i;
    for (i = 0; i < NV; i++) {
        const float *p = V[i].pos;
        float x = m[0] * p[0] + m[4] * p[1] + m[8] * p[2] + m[12] * p[3];
        float y = m[1] * p[0] + m[5] * p[1] + m[9] * p[2] + m[13] * p[3];
        float z = m[2] * p[0] + m[6] * p[1] + m[10] * p[2] + m[14] * p[3];
        float w = m[3] * p[0] + m[7] * p[1] + m[11] * p[2] + m[15] * p[3];
        double iw, xw, yw, zw;
        CX[i] = x, CY[i] = y, CZ[i] = z, CW[i] = w;
        OC[i] = (z + w < 0) | ((w - z < 0) << 1) | ((x + GUARD * w < 0) << 2) | ((GUARD * w - x < 0) << 3) |
                ((y + GUARD * w < 0) << 4) | ((GUARD * w - y < 0) << 5);
        iw = 1.0 / CW[i];
        xw = kox + CX[i] * iw * ksx;
        yw = koy + CY[i] * iw * ksy;
        zw = koz + CZ[i] * iw * ksz;
        X16[i] = mga_irint_nearest(xw * 16.0);
        Y16[i] = mga_irint_nearest(yw * 16.0);
        W[i].x = (float)xw - 0.5f;
        W[i].y = (float)yw - 0.375f;
        W[i].z = (float)(zw < 0 ? 0 : zw > 1 ? 1 : zw);
        W[i].rhw = (float)iw;
        W[i].bgra = 0xFFFFFFFFu;
        W[i].u0 = V[i].tex[0];
        W[i].v0 = V[i].tex[1];
        FU[i] = mga_ifloor(W[i].u0);
        FV[i] = mga_ifloor(W[i].v0);
    }
    sink += (uint32_t)X16[NV - 1] + OC[NV / 2] + (uint32_t)FU[7];
}

/* One frame of spans: 16.16 texture steps across and down, the texel modulated by a colour, RGB565 out */
static void pixel_frame(void)
{
    int x, y;
    for (y = 0; y < SPAN_H; y++) {
        uint32_t u = (uint32_t)y << 12, v = (uint32_t)y << 14;
        const uint32_t du = 0x3400u + (uint32_t)y, dv = 0x0900u;
        const unsigned shade = 16u + ((unsigned)y & 15u);
        uint16_t *d = span + y * SPAN_W;
        for (x = 0; x < SPAN_W; x++) {
            const unsigned t = texb[((v >> 16) & 63u) << 6 | ((u >> 16) & 63u)];
            const unsigned r = ((t >> 11) * shade) >> 5, g = (((t >> 5) & 63u) * shade) >> 5, b = ((t & 31u) * shade) >> 5;
            d[x] = (uint16_t)(r << 11 | g << 5 | b);
            u += du, v += dv;
        }
    }
    sink += span[SPAN_W * SPAN_H / 2];
}

static void mem_copy(void)
{
    memcpy(copy_b, copy_a, COPY_BYTES);
    sink += copy_b[COPY_BYTES / 3];
}

/* The best rate of WINDOWS windows: units done in a window over its time */
static double best_rate(void (*work)(void), double units, uint32_t (*now_us)(void))
{
    double best = 0;
    int k;
    for (k = 0; k < WINDOWS; k++) {
        const uint32_t t0 = now_us();
        uint32_t t;
        unsigned n = 0;
        do {
            work();
            n++;
            t = now_us() - t0;
        } while (t < WIN_US);
        if (n * units / (t / 1e6) > best)
            best = n * units / (t / 1e6);
    }
    return best;
}

#if defined(__i386__) || defined(__x86_64__)
static uint16_t fpu_cw(uint16_t set)
{
    uint16_t old;
    __asm__ __volatile__("fnstcw %0" : "=m"(old));
    __asm__ __volatile__("fldcw %0" : : "m"(set));
    return old;
}
#endif

int dgl_cpurate(dgl_cpurate_t *out, uint32_t (*now_us)(void))
{
    const uint32_t t0 = now_us();
    double f, p, m, g;
#if defined(__i386__) || defined(__x86_64__)
    const uint16_t cw = fpu_cw(0x027F);         /* (DOS-GL's own control word: FPU_ENTER) */
#endif
    memset(out, 0, sizeof *out);
    if (!(B = (work_t *)malloc(sizeof *B))) {
#if defined(__i386__) || defined(__x86_64__)
        fpu_cw(cw);
#endif
        return 0;
    }
    make_data();
    front_batch();                              /* (warm: the caches and the pages) */
    pixel_frame();
    mem_copy();
    f = best_rate(front_batch, NV, now_us);
    p = best_rate(pixel_frame, SPAN_W * SPAN_H, now_us);
    m = best_rate(mem_copy, COPY_BYTES / 1024.0, now_us);
#if defined(__i386__) || defined(__x86_64__)
    fpu_cw(cw);
#endif
    free(B);
    B = NULL;
    g = mga_pow((f / REF_FRONT) * (p / REF_PIXEL) * (m / REF_MEM), 1.0 / 3.0);
    out->front = (uint32_t)(f + 0.5);
    out->pixel = (uint32_t)(p + 0.5);
    out->mem = (uint32_t)(m + 0.5);
    out->rating = (int)(g * 100.0 + 0.5);
    if (out->rating < 1)
        out->rating = 1;
    out->ms = (now_us() - t0 + 500u) / 1000u;
    out->provisional = REF_PROVISIONAL;
    return out->rating;
}

int dgl_cpurate_line(const dgl_cpurate_t *r, char *buf, int size)
{
    return snprintf(buf, (size_t)size, "CPURATE %d front=%lu pixel=%lu mem=%lu ms=%lu ref=%s", r->rating,
                    (unsigned long)r->front, (unsigned long)r->pixel, (unsigned long)r->mem, (unsigned long)r->ms,
                    r->provisional ? "provisional" : "ryzen9");
}
