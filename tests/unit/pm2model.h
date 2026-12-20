/* pm2model.h - a model of the Permedia 2's rectangle primitive as the layer reads TI's and X.Org's descriptions
 * (test_pm2_2d.c's, shared with test_pm2_attach.c): the graphics registers' writes (PM2_IO: the layer's pm2_rd and
 * pm2_wr are these) drawn into vram, VRAM bytes. With PM2MODEL_R0 (an array of region 0's words) the direct
 * registers' writes are kept there and read back from it (InFIFOSpace always 256). Included once, by one test. */
#ifndef PM2MODEL_H
#define PM2MODEL_H

#define VRAM (4u << 20)
static uint8_t *vram;

/* ---- The model */
static struct {
    uint32_t wbase, rmode, rpixel, soff, pdl, dda, cc, bc, rast, origin, size;
    int mode;                           /* 0 idle, 1 waiting for mask words, 2 for host data */
    int x0, y0, w, h, row, col, i;
    uint32_t reg;
} g;
static int bad_writes;

static int bpb(void) { return g.rpixel == 0 ? 1 : g.rpixel == 1 ? 2 : g.rpixel == 4 ? 3 : 4; }
static unsigned width(void)
{
    unsigned k, s = 0;
    for (k = 0; k < 3; k++) {
        const unsigned p = (g.rmode >> (3 * k)) & 7u;
        s += p ? 16u << p : 0u;
    }
    return s;
}
static void put(uint32_t a, uint32_t v)
{
    int k;
    for (k = 0; k < bpb(); k++)
        if (a * (uint32_t)bpb() + (uint32_t)k < VRAM)
            vram[a * (uint32_t)bpb() + (uint32_t)k] = (uint8_t)(v >> (8 * k));
}
static uint32_t get(uint32_t a)
{
    uint32_t v = 0;
    int k;
    for (k = 0; k < bpb(); k++)
        v |= (uint32_t)vram[(a * (uint32_t)bpb() + (uint32_t)k) % VRAM] << (8 * k);
    return v;
}
static int32_t sext(uint32_t v, int bits) { return (int32_t)(v << (32 - bits)) >> (32 - bits); }
static uint32_t at(int x, int y) { return g.wbase + (uint32_t)(y * (int)width() + x); }

static void render(uint32_t v)
{
    const int x0 = (int)(g.origin & 0xFFF), y0 = (int)((g.origin >> 16) & 0xFFF);
    const int w = (int)(g.size & 0xFFF), h = (int)((g.size >> 16) & 0xFFF);
    int xx, yy, k;
    if ((v & 0xC0u) != PM2_RENDER_RECTANGLE)
        bad_writes++;
    if (v & (PM2_RENDER_SYNC_ON_MASK | PM2_RENDER_SYNC_ON_HOST)) {
        g.mode = (v & PM2_RENDER_SYNC_ON_MASK) ? 1 : 2;
        g.x0 = x0, g.y0 = y0, g.w = w, g.h = h, g.row = g.col = g.i = 0;
        if (g.mode == 1 && !(g.rast & PM2_RM_MASK_EACH_LINE))
            bad_writes++;
        if (!w || !h)
            g.mode = 0;
        return;
    }
    if (v & PM2_RENDER_FAST_FILL) {
        if (bpb() == 3 && (g.bc & 0xFFu) * 0x01010101u != g.bc)
            bad_writes++;                       /* (TI: at 24 bits a block fill only of a grey) */
        for (yy = 0; yy < h; yy++)
            for (xx = 0; xx < w; xx++)
                put(at(x0 + xx, y0 + yy), g.bc);
        return;
    }
    if (g.rmode & PM2_FBRM_READ_SOURCE) {
        const int incx = (v & PM2_RENDER_INC_X) != 0, incy = (v & PM2_RENDER_INC_Y) != 0;
        const int32_t off = sext(g.soff, 24);
        if (g.rmode & PM2_FBRM_PACKED) {
            const int ppw = 4 / bpb(), rel = sext(g.pdl >> 29, 3);
            if (bpb() == 3)
                bad_writes++;                   /* (no packed copies at 24 bits in the layer) */
            const int xl = (int)((g.pdl >> 16) & 0xFFF), xr = (int)(g.pdl & 0xFFF);
            int X;
            for (yy = incy ? 0 : h - 1; incy ? yy < h : yy >= 0; yy += incy ? 1 : -1)
                for (X = incx ? 0 : w - 1; incx ? X < w : X >= 0; X += incx ? 1 : -1)
                    for (k = incx ? 0 : ppw - 1; incx ? k < ppw : k >= 0; k += incx ? 1 : -1) {
                        const int x = (x0 + X) * ppw + k;
                        uint32_t d;
                        if (x < xl || x >= xr)
                            continue;
                        d = at(x, y0 + yy);
                        put(d, get((uint32_t)((int32_t)d + off - rel)));
                    }
        } else
            for (yy = incy ? 0 : h - 1; incy ? yy < h : yy >= 0; yy += incy ? 1 : -1)
                for (xx = incx ? 0 : w - 1; incx ? xx < w : xx >= 0; xx += incx ? 1 : -1) {
                    const uint32_t d = at(x0 + xx, y0 + yy);
                    put(d, get((uint32_t)((int32_t)d + off)));
                }
        return;
    }
    if (g.dda & 1u) {
        for (yy = 0; yy < h; yy++)
            for (xx = 0; xx < w; xx++)
                put(at(x0 + xx, y0 + yy), g.cc);
        return;
    }
    bad_writes++;
}

static void mask_word(uint32_t v)
{
    const int nw = (g.w + 31) / 32;
    int b;
    if (g.mode != 1) {
        bad_writes++;
        return;
    }
    for (b = 0; b < 32; b++) {
        const int x = g.col * 32 + b;
        int set = (int)((v >> b) & 1u);
        if (x >= g.w)
            break;
        if (g.rast & PM2_RM_INVERT_MASK)
            set = !set;
        if (set)
            put(at(g.x0 + x, g.y0 + g.row), g.cc);
    }
    if (++g.col == nw && (g.col = 0, ++g.row == g.h))
        g.mode = 0;
}

static void host_word(uint32_t v)
{
    if (g.mode != 2 || (g.reg == PM2_COLOR && (g.dda & 1u))) {
        bad_writes++;
        return;
    }
    put(at(g.x0 + g.i % g.w, g.y0 + g.i / g.w), v);
    if (++g.i == g.w * g.h)
        g.mode = 0;
}

#ifdef PM2MODEL_R0
__attribute__((unused)) static uint32_t pm2_rd(uint32_t off)
{
    return off == PM2_R0_IN_FIFO_SPACE ? 256u : PM2MODEL_R0[(off & 0xFFFFu) >> 2];
}
#else
__attribute__((unused)) static uint32_t pm2_rd(uint32_t off) { return off == PM2_R0_IN_FIFO_SPACE ? 256u : 0u; }
#endif
static unsigned long pm2model_gwrites;          /* (the graphics registers' writes: the input FIFO's, 8000h up) */
static void pm2_wr(uint32_t off, uint32_t v)
{
    if (off >= 0x8000u)
        pm2model_gwrites++;
    if (g.mode && off != PM2_BITMASK_PATTERN && off != PM2_COLOR && off != PM2_FB_SOURCE_DATA)
        bad_writes++;                           /* (a register between a primitive and its data) */
    g.reg = off;
    switch (off) {
    case PM2_FB_WINDOW_BASE: g.wbase = v; break;
    case PM2_FB_READ_MODE: g.rmode = v; break;
    case PM2_FB_READ_PIXEL: g.rpixel = v; break;
    case PM2_FB_SOURCE_OFFSET: g.soff = v; break;
    case PM2_PACKED_DATA_LIMITS: g.pdl = v; break;
    case PM2_COLOR_DDA_MODE: g.dda = v; break;
    case PM2_CONSTANT_COLOR: g.cc = v; break;
    case PM2_FB_BLOCK_COLOR: g.bc = v; break;
    case PM2_RASTERIZER_MODE: g.rast = v; break;
    case PM2_RECTANGLE_ORIGIN: g.origin = v; break;
    case PM2_RECTANGLE_SIZE: g.size = v; break;
    case PM2_RENDER: render(v); break;
    case PM2_BITMASK_PATTERN: mask_word(v); break;
    case PM2_COLOR: case PM2_FB_SOURCE_DATA: host_word(v); break;
    }
#ifdef PM2MODEL_R0
    if (off < 0x8000u)
        PM2MODEL_R0[off >> 2] = v;
#endif
}

#endif
