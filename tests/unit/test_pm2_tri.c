/* test_pm2_tri.c - the Permedia 2 layer's 3D set-up (hal/src/3dlabs/tri.c, tex.c; docs/3dlabs.md, PM2) on a model of
 * the chip's register interface as TI's Programmer's Reference describes it: the input FIFO's room (InFIFOSpace,
 * random and often small: no word written beyond the room last read), the Delta's three float vertex stores
 * (0x9180, 0x9200, 0x9280 + 8 x slot) and DrawTriangle (0x9308). For every triangle:
 *   - each store holds its vertex: x and y plus the bias, z clamped to 0..1, the colour as four floats c / 255 or one
 *     packed ARGB word, the fog index, s t q (u, v in maps or texels times the scale, the whole repeats taken off,
 *     times q under perspective) in the slots TI's table 5.1 gives;
 *   - DrawTriangle is the last word, with the trapezoid, texture, fog, sub-pixel and reject-negative bits as set;
 * the state's words as the calls set them (DeltaMode's depth format, fog, texture, smooth, depth, sub-pixel, clamp,
 * parameter mode, culling, colour order; DitherMode and AlphaBlendMode for 5:6:5 as X.Org's Xv writes them, plus
 * NoAlphaBuffer; the localbuffer's formats for Z16 and Z15 + S1; DepthMode, StencilMode, the texture's words, the
 * LUT's load, YUVMode's chroma test); pm2_3d_clear's block fills and the localbuffer's FBWindowBase put back; and
 * tex.c's layout (strides from TI's widths, rows, CI4's nibbles, the refusals). This checks the layer against the
 * references' reading of the chip, not the chip: PM2TRI0 and PM2TRI do. */
#include "unit.h"
#include <math.h>
#include <stdint.h>
#include <stdlib.h>

#define PM2_IO
#include "3dlabs/pm2.h"
#include "mga/sys.h"

/* ---- The model: the registers as written, the FIFO's room */
static uint32_t regs[0x10000 / 4];
static uint32_t r0mem[0x10000 / 4];             /* (pm2.r0: the output FIFO's word for pm2_sync) */
static uint8_t *vram;
static long budget = 256;                       /* words the layer may write since its last InFIFOSpace read */
static int overruns, small_room = 1;
static uint32_t rng = 12345;
static int draws, checked;
static uint32_t last_write;
static uint32_t log_regs[4096], log_vals[4096];
static int nlog;
/* (the stream hashed while hashing: test_stream's word-for-word check of the layer's writes) */
static uint32_t stream_hash;
static int hashing;
static uint32_t other_hash;
static int other_hashing;

static uint32_t rnd(uint32_t n)
{
    rng = rng * 1103515245u + 12345u;
    return n ? (rng >> 8) % n : 0;
}

static void check_draw(void);

static uint32_t pm2_rd(uint32_t off)
{
    switch (off) {
    case PM2_R0_IN_FIFO_SPACE: {
        uint32_t room = small_room ? (rnd(4) == 0 ? 0u : rnd(48)) : 256u;
        if ((long)room < budget)                /* (the room only grows without writes) */
            room = (uint32_t)budget;
        if (room > 256)
            room = 256;
        budget = (long)room;
        return room;
    }
    case PM2_R0_OUT_FIFO_WORDS: return 1;
    case PM2_R0_DMA_COUNT: return 0;
    case PM2_R0_ERROR_FLAGS: return 0;
    default: return regs[(off & 0xFFFFu) >> 2];
    }
}

static void pm2_wr(uint32_t off, uint32_t v)
{
    if (off >= 0x8000u && --budget < 0)
        overruns++;
    regs[(off & 0xFFFFu) >> 2] = v;
    last_write = off;
    if (nlog < 4096)
        log_vals[nlog] = v, log_regs[nlog++] = off;
    if (hashing)
        stream_hash = ((stream_hash ^ off) * 16777619u ^ v) * 16777619u;
    if (other_hashing && hashing && !(off >= PM2_V0_FLOAT(0) && off < PM2_V0_FLOAT(0) + 3u * 0x80u))
        other_hash = ((other_hash ^ off) * 16777619u ^ v) * 16777619u;
    if (off == PM2_DRAW_TRIANGLE)
        check_draw();
}

pm2_chip pm2;
void (*pm2_trace)(const char *step, uint32_t a, uint32_t b);
uint8_t pm2_dac_read(uint8_t index) { (void)index; return 0x10; }
void pm2_dac_write(uint8_t index, uint8_t value) { (void)index, (void)value; }
void pm2_palette_read(uint8_t rgb[768]) { memset(rgb, 0, 768); }
void pm2_palette_write(const uint8_t rgb[768]) { (void)rgb; }
uint8_t pm2_sr_read(uint8_t index) { (void)index; return 0; }
void pm2_sr_write(uint8_t index, uint8_t value) { (void)index, (void)value; }
uint8_t pm2_gr_read(uint8_t index) { (void)index; return 0; }
void pm2_gr_write(uint8_t index, uint8_t value) { (void)index, (void)value; }
int pm2_mclk_restore(void) { return 0; }
int pm2_ports_real(uint8_t *was, uint8_t *seen) { (void)was, (void)seen; return 1; }
uint32_t pm2_chip_config(void) { return PM2_CC_VGA_ENABLE; }
int pm2_vga_on(void) { return 1; }
static uint32_t now_us;
uint32_t sys_time_us(void) { return now_us += 3; }
void sys_delay_us(uint32_t us) { now_us += us; }
static uint8_t bda;
void *sys_real_ptr(uint16_t seg, uint16_t off) { (void)seg, (void)off; return &bda; }
int sys_rm_int(uint8_t intno, sys_rmregs *r) { (void)intno, (void)r; return 0; }
void *sys_alloc(uint32_t bytes) { return calloc(1, bytes); }
void sys_free(void *p) { free(p); }

uint32_t pm2_bios_mem_config, pm2_bios_boot;
int pm2_bios_mem_known;
/* (no DMA here: dma.c's face, idle) */
int pm2_dma_on;
uint32_t *pm2_dma_buf, pm2_dma_wp, pm2_dma_kicks, pm2_dma_waits;
uint16_t pm2_dma_pci_read_at_start, pm2_dma_pci_written_at_start, pm2_dma_pci_read_at_stop, pm2_dma_pci_written_at_stop;
int pm2_dma_room(uint32_t words) { (void)words; return 0; }
int pm2_dma_flush(int wait) { (void)wait; return 0; }
int pm2_dma_pending(void) { return 0; }
void pm2_dma_poke(void) {}
void pm2_dma_stop(void) {}
void pm2_dma_reset(void) {}
#include "../../hal/src/3dlabs/fifo.c"
#include "../../hal/src/3dlabs/mode.c"
#include "../../hal/src/3dlabs/engine2d.c"
#include "../../hal/src/3dlabs/tri.c"
#include "../../hal/src/3dlabs/tex.c"

static float slot(int store, int s)
{
    float f;
    const uint32_t u = regs[(PM2_V0_FLOAT(s) + (uint32_t)store * 0x80u) >> 2];
    memcpy(&f, &u, 4);
    return f;
}
static uint32_t reg(uint32_t off) { return regs[off >> 2]; }

/* What the test sent, for check_draw */
static const pm2_vertex *want[3];
static int want_tex, want_fog, want_flat;
static pm2_texture want_t;

static int near_f(double a, double b) { return fabs(a - b) <= 1e-4 * (fabs(b) > 1 ? fabs(b) : 1); }

/* Whether store holds want[i] in every slot the state reads (report: each slot that doesn't, a failed check) */
#define T(c) do { if (!(c)) { if (report) CHECK(c); ok = 0; } } while (0)
static int reordered;
static int vtx_ok(int store, int i, double su, double sv, int report)
{
    const pm2_vertex *p = want[i];
    const uint32_t c = want_flat ? want[2]->argb : p->argb;
    const int z = (reg(PM2_LB_WRITE_MODE) & 1u) || (reg(PM2_LB_READ_MODE) & PM2_LBRM_READ_DEST) || !pm2_3d_reuse;
    int ok = 1;
    T(slot(store, PM2_VS_X) == p->x + pm2_3d_xy_bias);
    T(slot(store, PM2_VS_Y) == p->y + pm2_3d_xy_bias);
    if (z)
        T(slot(store, PM2_VS_Z) == (p->z < 0 ? 0.0f : p->z > 1 ? 1.0f : p->z));
    if (pm2_3d_packed)
        T(regs[(PM2_V0_FLOAT(PM2_VS_PACKED) + (uint32_t)store * 0x80u) >> 2] == c);
    else {
        T(near_f(slot(store, PM2_VS_R), ((c >> 16) & 255) / 255.0));
        T(near_f(slot(store, PM2_VS_G), ((c >> 8) & 255) / 255.0));
        T(near_f(slot(store, PM2_VS_B), (c & 255) / 255.0));
        T(near_f(slot(store, PM2_VS_A), (c >> 24) / 255.0));
    }
    if (want_fog)
        T(slot(store, PM2_VS_F) == p->f);
    if (want_tex) {
        const int persp = pm2_3d_persp || want[0]->q != want[1]->q || want[0]->q != want[2]->q;
        const double q = persp ? p->q : 1.0;
        const double w = (double)(1 << want_t.lw), h = (double)(1 << want_t.lh);
        double s = (p->u - su) * w + pm2_3d_st_bias, t = (p->v - sv) * h + pm2_3d_st_bias;
        if (!pm2_3d_st_texels)
            s /= w, t /= h;
        s *= pm2_3d_st_mul, t *= pm2_3d_st_mul;
        T(near_f(slot(store, PM2_VS_S), s * q));
        T(near_f(slot(store, PM2_VS_T), t * q));
        T(near_f(slot(store, PM2_VS_Q), q));
        T(fabs(slot(store, PM2_VS_S) / q) < 64);     /* (the repeats taken off keep s small) */
    }
    return ok;
}
#undef T

/* (test_stream: each triangle's three stores in the slots the state reads, as the run without reuse sent them, and
   the run with it compared: the same three vertices, in an order the Delta treats alike) */
#define MAX_REC 4096
static int recording = -1, nrec, rec_bad;
static uint32_t rec[MAX_REC][3][16], rec_mask[MAX_REC], rec_cull[MAX_REC];
static uint32_t state_mask(void)
{
    const uint32_t cmd = reg(PM2_DRAW_TRIANGLE);
    const int z = (reg(PM2_LB_WRITE_MODE) & 1u) || (reg(PM2_LB_READ_MODE) & PM2_LBRM_READ_DEST);
    return 1u << PM2_VS_X | 1u << PM2_VS_Y | (z ? 1u << PM2_VS_Z : 0u)
           | (pm2_3d_packed ? 1u << PM2_VS_PACKED : 15u << PM2_VS_R) | (cmd & PM2_RENDER_FOG ? 1u << PM2_VS_F : 0u)
           | (cmd & PM2_RENDER_TEXTURE ? 7u : 0u);
}
static uint32_t store_word(int store, int s) { return regs[(PM2_V0_FLOAT(s) + (uint32_t)store * 0x80u) >> 2]; }
static void record_draw(void)
{
    static const int perm[6][3] = { { 0, 1, 2 }, { 1, 2, 0 }, { 2, 0, 1 }, { 0, 2, 1 }, { 2, 1, 0 }, { 1, 0, 2 } };
    const uint32_t m = state_mask();
    int i, s, k, same = 0;
    if (nrec >= MAX_REC)
        return;
    if (recording == 1) {                       /* (the run without reuse: identity order) */
        for (i = 0; i < 3; i++)
            for (s = 0; s < 16; s++)
                rec[nrec][i][s] = m >> s & 1u ? store_word(i, s) : 0u;
        rec_mask[nrec] = m, rec_cull[nrec] = (reg(PM2_DELTA_MODE) & PM2_DM_BACKFACE_CULL) != 0;
    } else {
        if (m != rec_mask[nrec])
            rec_bad++;
        for (k = 0; k < (rec_cull[nrec] ? 3 : 6) && !same; k++) {
            same = 1;
            for (i = 0; i < 3 && same; i++)
                for (s = 0; s < 16; s++)
                    if ((m >> s & 1u) && store_word(perm[k][i], s) != rec[nrec][i][s])
                        same = 0;
        }
        rec_bad += !same;
    }
    nrec++;
}

static void check_draw(void)
{
    const uint32_t cmd = reg(PM2_DRAW_TRIANGLE);
    double su = 0, sv = 0;
    int i;
    draws++;
    if (!want[0])
        return;
    checked++;
    CHECK_EQ(cmd & 0xC0u, PM2_RENDER_TRAPEZOID);
    CHECK_EQ((cmd & PM2_RENDER_TEXTURE) != 0, want_tex);
    CHECK_EQ((cmd & PM2_RENDER_FOG) != 0, want_fog);
    CHECK_EQ((cmd & PM2_RENDER_SUBPIXEL) != 0, pm2_3d_subpixel);
    if (want_tex) {                             /* (the whole repeats the layer takes off) */
        double lo = want[0]->u, lov = want[0]->v;
        for (i = 1; i < 3; i++) {
            if (want[i]->u < lo) lo = want[i]->u;
            if (want[i]->v < lov) lov = want[i]->v;
        }
        su = floor(lo + 1e-6), sv = floor(lov + 1e-6);
        if (want_t.wrap_s == PM2_WRAP_MIRROR)
            su = 2 * floor(su / 2);
        if (want_t.wrap_s == PM2_WRAP_CLAMP)
            su = 0;
        if (want_t.wrap_t == PM2_WRAP_MIRROR)
            sv = 2 * floor(sv / 2);
        if (want_t.wrap_t == PM2_WRAP_CLAMP)
            sv = 0;
    }
    /* (with the stores reused each vertex is in some store - any order, rotations only while the Delta culls - and
       z is sent only with the localbuffer read or written) */
    {
        static const int perm[6][3] = { { 0, 1, 2 }, { 1, 2, 0 }, { 2, 0, 1 }, { 0, 2, 1 }, { 2, 1, 0 }, { 1, 0, 2 } };
        const int nperm = !pm2_3d_reuse ? 1 : reg(PM2_DELTA_MODE) & PM2_DM_BACKFACE_CULL ? 3 : 6;
        int k, found = -1;
        for (k = 0; k < nperm && found < 0; k++)
            if (vtx_ok(perm[k][0], 0, su, sv, 0) && vtx_ok(perm[k][1], 1, su, sv, 0)
                && vtx_ok(perm[k][2], 2, su, sv, 0))
                found = k;
        if (found < 0)
            for (i = 0; i < 3; i++)
                (void)vtx_ok(i, i, su, sv, 1);  /* (said, slot by slot) */
        else if (pm2_3d_reuse)
            reordered += found != 0;
    }
    if (recording >= 0)
        record_draw();
}

static pm2_vertex rv(void)
{
    pm2_vertex v;
    memset(&v, 0, sizeof v);
    v.x = (float)rnd(64000) / 100.0f, v.y = (float)rnd(48000) / 100.0f;
    v.z = (float)rnd(1300) / 1000.0f - 0.1f, v.q = 0.25f + (float)rnd(750) / 1000.0f;
    v.argb = rnd(0x10000) << 16 | rnd(0x10000), v.f = (float)rnd(1000) / 1000.0f;
    v.u = (float)rnd(20000) / 1000.0f - 10.0f, v.v = (float)rnd(20000) / 1000.0f - 10.0f;
    return v;
}

static void draw(const pm2_vertex *a, const pm2_vertex *b, const pm2_vertex *c)
{
    want[0] = a, want[1] = b, want[2] = c;
    CHECK(pm2_tri(a, b, c) >= 0);
    want[0] = NULL;
}

static void setup(void)
{
    static int once;
    if (!once) {
        vram = calloc(1, 4u << 20);
        once = 1;
    }
    memset(regs, 0, sizeof regs);
    pm2.r0 = r0mem;
    r0mem[PM2_R0_OUT_FIFO >> 2] = PM2_SYNC_TAG;
    pm2.fb = vram;
    pm2.vram_bytes = 4u << 20;
    pm2.fifo_idle = 256;
    pm2_dead = 0;
    budget = 256;
}

static void test_state(void)
{
    pm2_texture t;
    setup();
    CHECK_EQ(pm2_3d_st_texels, 1);                          /* (the card's scale: 2048 texels to 1.0) */
    CHECK(pm2_3d_st_mul == 1.0f / 2048.0f);
    CHECK_EQ(pm2_3d_target(0, 640, 16, 640, 480), 0);
    CHECK_EQ(pm2_3d_zbuf(1u << 20, 640, 0), 0);
    CHECK_EQ(pm2_3d_begin(), 0);
    CHECK_EQ(overruns, 0);
    CHECK_EQ(reg(PM2_RASTERIZER_MODE), 0);                  /* (BiasCoordinates 0 with the Delta) */
    CHECK_EQ(reg(PM2_DITHER_MODE), 0x10401u);               /* (X.Org's Xv for 5:6:5: RGB, the extension bit, on) */
    CHECK_EQ(reg(PM2_ALPHA_BLEND_MODE), 0);
    CHECK_EQ(reg(PM2_FB_READ_PIXEL), 1);
    CHECK_EQ(reg(PM2_FB_READ_MODE), 0x0E4u);                /* (640's PP, no destination read) */
    CHECK_EQ(reg(PM2_SCISSOR_MODE), 1);
    CHECK_EQ(reg(PM2_SCISSOR_MAX_XY), 480u << 16 | 640u);
    CHECK_EQ(reg(PM2_LB_WINDOW_BASE), 0x80000u);            /* (1 MB in 16-bit pixels) */
    CHECK_EQ(reg(PM2_LB_READ_FORMAT), 0);
    CHECK_EQ(reg(PM2_WINDOW), PM2_WINDOW_NO_LB_UPDATE);     /* (no depth: no localbuffer writes) */
    CHECK_EQ(reg(PM2_DELTA_MODE), PM2_DM_DEPTH_16 | PM2_DM_SMOOTH | PM2_DM_SUBPIXEL | PM2_DM_CLAMP | 2u << 14);
    pm2_3d_blend(1, PM2_BLEND_TI_BLEND);
    /* (X.Org's Xv AlphaBlendMode for 5:6:5: 1 << 13 | 16's extension | 84 << 1 | 1; and NoAlphaBuffer) */
    CHECK_EQ(reg(PM2_ALPHA_BLEND_MODE), (1u << 13) | (1u << 16) | (84u << 1) | 1u | PM2_ABM_NO_ALPHA_BUFFER);
    CHECK_EQ(reg(PM2_FB_READ_MODE), 0x0E4u | PM2_FBRM_READ_DEST);
    CHECK_EQ(reg(PM2_ALPHA_BLEND_MODE) & PM2_ABM_RAMP, 0);
    pm2_3d_blend(1, PM2_BLEND_TI_PREMULT);                 /* (TI: PreMult needs BlendType Ramp) */
    CHECK_EQ(reg(PM2_ALPHA_BLEND_MODE) & PM2_ABM_RAMP, PM2_ABM_RAMP);
    pm2_3d_blend_type = 0;
    pm2_3d_blend(1, PM2_BLEND_TI_PREMULT);
    CHECK_EQ(reg(PM2_ALPHA_BLEND_MODE) & PM2_ABM_RAMP, 0);
    pm2_3d_blend_type = 1;
    pm2_3d_blend(1, PM2_BLEND_TI_BLEND);
    CHECK_EQ(reg(PM2_ALPHA_BLEND_MODE) & PM2_ABM_RAMP, PM2_ABM_RAMP);
    pm2_3d_blend_type = -1;
    pm2_3d_blend(1, PM2_BLEND_OP(PM2_BS_ONE, PM2_BD_ONE));
    CHECK_EQ((reg(PM2_ALPHA_BLEND_MODE) >> 1) & 0x7Fu, 17u);
    pm2_3d_blend(0, 0);
    CHECK_EQ(reg(PM2_ALPHA_BLEND_MODE), 0);
    pm2_3d_depth(1, PM2_Z_LEQUAL, 1);
    CHECK_EQ(reg(PM2_DEPTH_MODE), 1u | 2u | 3u << 4);
    CHECK_EQ(reg(PM2_LB_READ_MODE), 0x0E4u | PM2_LBRM_READ_DEST);
    CHECK_EQ(reg(PM2_LB_WRITE_MODE), 1);
    CHECK_EQ(reg(PM2_WINDOW), 0);
    CHECK(reg(PM2_DELTA_MODE) & PM2_DM_DEPTH);
    pm2_3d_depth(1, PM2_Z_LESS, 0);
    CHECK_EQ(reg(PM2_LB_WRITE_MODE), 0);
    /* (a test and no writes: DisableLBUpdate would override the test, the card's zfunc-*: it stays clear) */
    CHECK_EQ(reg(PM2_WINDOW), 0);
    CHECK_EQ(reg(PM2_LB_READ_MODE), 0x0E4u | PM2_LBRM_READ_DEST);
    pm2_3d_lb_update_off = 1;                               /* (the first runs' rule, for zfunc-lbu) */
    pm2_3d_depth(1, PM2_Z_LESS, 0);
    CHECK_EQ(reg(PM2_WINDOW), PM2_WINDOW_NO_LB_UPDATE);
    pm2_3d_lb_update_off = 0;
    pm2_3d_depth(1, PM2_Z_LESS, 0);
    CHECK_EQ(reg(PM2_WINDOW), 0);
    /* Z15 + S1 */
    CHECK_EQ(pm2_3d_zbuf(1u << 20, 640, 1), 0);
    pm2_3d_stencil(1, PM2_Z_EQUAL, 1, PM2_S_KEEP, PM2_S_ZERO, PM2_S_INVERT);
    CHECK_EQ(reg(PM2_LB_READ_FORMAT), 0xFu);
    CHECK_EQ(reg(PM2_LB_WRITE_FORMAT), 0xFu);
    CHECK_EQ(reg(PM2_DELTA_MODE) & PM2_DM_DEPTH_16, 0);     /* (15-bit depth for the Delta) */
    CHECK_EQ(reg(PM2_STENCIL_MODE), 1u | 5u << 1 | 1u << 4 | 0u << 7 | 2u << 10);
    CHECK_EQ(reg(PM2_STENCIL_DATA), 1u | 1u << 8 | 1u << 16);
    CHECK_EQ(reg(PM2_LB_WRITE_MODE), 1);
    pm2_3d_stencil(0, 0, 0, 0, 0, 0);
    pm2_3d_depth(0, PM2_Z_ALWAYS, 0);
    CHECK_EQ(pm2_3d_zbuf(1u << 20, 640, 0), 0);
    CHECK(reg(PM2_DELTA_MODE) & PM2_DM_DEPTH_16);
    CHECK_EQ(reg(PM2_DELTA_MODE) & PM2_DM_DEPTH, 0);
    /* fog, culling, flat */
    pm2_3d_fog(1, 0xC86432);
    CHECK_EQ(reg(PM2_FOG_MODE), 1);
    CHECK_EQ(reg(PM2_FOG_COLOR), 0x003264C8u);              /* (red in the low byte) */
    CHECK(reg(PM2_DELTA_MODE) & PM2_DM_FOG);
    pm2_3d_fog(0, 0);
    pm2_3d_cull(1);
    CHECK(reg(PM2_DELTA_MODE) & PM2_DM_BACKFACE_CULL);
    pm2_3d_cull(0);
    CHECK_EQ(reg(PM2_DELTA_MODE) & PM2_DM_BACKFACE_CULL, 0);
    pm2_3d_flat_const = 1;
    pm2_3d_smooth(0);
    CHECK_EQ(reg(PM2_COLOR_DDA_MODE), 1);
    CHECK_EQ(reg(PM2_DELTA_MODE) & PM2_DM_SMOOTH, 0);
    pm2_3d_smooth(1);
    CHECK_EQ(reg(PM2_COLOR_DDA_MODE), 3);
    pm2_3d_flat_const = 0;
    /* a texture: 565 256 x 64 LINEAR, repeat and mirror, MODULATE, at 2 MB */
    memset(&t, 0, sizeof t);
    t.base = 2u << 20, t.fmt = PM2_TF_565, t.lw = 8, t.lh = 6, t.linear = 1, t.wrap_s = PM2_WRAP_REPEAT;
    t.wrap_t = PM2_WRAP_MIRROR, t.env = PM2_ENV_MODULATE;
    pm2_3d_texture(&t);
    CHECK_EQ(reg(PM2_TEXTURE_COLOR_MODE), 1u | 0u << 1);
    CHECK_EQ(reg(PM2_TEXTURE_READ_MODE), 1u | 1u << 1 | 2u << 3 | 8u << 9 | 6u << 13 | 1u << 17);
    CHECK_EQ(reg(PM2_TEXTURE_MAP_FORMAT), 0x093u | 1u << 19);  /* (256: PP 3 2 2; 16-bit texels) */
    CHECK_EQ(reg(PM2_TEXTURE_DATA_FORMAT), 0u | 1u << 5 | 1u << 6);    /* (5:6:5: format 0 + the extension; RGB) */
    CHECK_EQ(reg(PM2_TEXTURE_BASE_ADDRESS), (2u << 20) / 2u);
    CHECK_EQ(reg(PM2_TEXTURE_ADDR_MODE), 3u);               /* (perspective on: the default) */
    CHECK(reg(PM2_DELTA_MODE) & PM2_DM_TEXTURE);
    t.fmt = PM2_TF_CI4, t.lut = 1, t.lut_page = 5, t.env = PM2_ENV_COPY, t.lw = t.lh = 4;
    pm2_3d_texture(&t);
    CHECK_EQ(reg(PM2_TEXTURE_MAP_FORMAT), 0x001u | 3u << 19);  /* (16 texels a row: the stride 32) */
    CHECK_EQ(reg(PM2_TEXTURE_DATA_FORMAT), 15u | 1u << 5);
    CHECK_EQ(reg(PM2_TEXTURE_BASE_ADDRESS), (2u << 20) * 2u);  /* (in 4-bit texels) */
    CHECK_EQ(reg(PM2_TEXEL_LUT_MODE), 1);
    CHECK_EQ(reg(PM2_TEXEL_LUT_INDEX), 5u << 4);
    CHECK_EQ(reg(PM2_TEXTURE_COLOR_MODE), 1u | 3u << 1);
    pm2_3d_chroma(2, 0x00E000E0u, 0xFFFF20FFu, 1);
    CHECK_EQ(reg(PM2_YUV_MODE), 2u << 1 | 1u << 4);
    CHECK_EQ(reg(PM2_CHROMA_LOWER), 0x00E000E0u);           /* (ABGR: E0 red, 00 green, E0 blue) */
    CHECK_EQ(reg(PM2_CHROMA_UPPER), 0xFFFF20FFu);
    pm2_3d_chroma(0, 0, 0, 0);
    pm2_3d_texture(NULL);
    CHECK_EQ(reg(PM2_TEXTURE_COLOR_MODE), 0);
    CHECK_EQ(reg(PM2_DELTA_MODE) & PM2_DM_TEXTURE, 0);
    {   /* the LUT: the index, then ABGR words */
        uint32_t lut[3] = { 0x80112233u, 0xFF445566u, 0x00778899u };
        nlog = 0;
        pm2_3d_lut(7, lut, 3);
        CHECK_EQ(log_regs[0], PM2_TEXEL_LUT_INDEX);
        CHECK_EQ(reg(PM2_TEXEL_LUT_INDEX), 7);
        CHECK_EQ(log_regs[3], PM2_TEXEL_LUT_DATA);
        CHECK_EQ(reg(PM2_TEXEL_LUT_DATA), 0x00998877u);
    }
    CHECK_EQ(overruns, 0);
    pm2_3d_end();
}

static void test_triangles(void)
{
    pm2_texture t;
    int i, k;
    setup();
    small_room = 1;
    CHECK_EQ(pm2_3d_target(0, 640, 16, 640, 480), 0);
    CHECK_EQ(pm2_3d_begin(), 0);
    for (k = 0; k < 8; k++) {
        pm2_3d_packed = k & 1;
        pm2_3d_xy_bias = k & 2 ? -0.5f : 0.0f;
        pm2_3d_subpixel = !(k & 4);
        want_tex = want_fog = want_flat = 0;
        for (i = 0; i < 200; i++) {
            pm2_vertex a = rv(), b = rv(), c = rv();
            draw(&a, &b, &c);
            CHECK_EQ(last_write, PM2_DRAW_TRIANGLE);
        }
    }
    pm2_3d_packed = 0, pm2_3d_xy_bias = 0, pm2_3d_subpixel = 1;
    CHECK(reg(PM2_DELTA_MODE) & PM2_DM_SUBPIXEL);
    pm2_3d_packed = 1;                                      /* (DeltaMode's colour order with the packed word) */
    pm2_3d_cull(0);
    CHECK(reg(PM2_DELTA_MODE) & PM2_DM_COLOR_ORDER_RGB);
    pm2_3d_packed = 0;
    pm2_3d_cull(0);
    /* fog; flat (vertex c's colour in all three) */
    pm2_3d_fog(1, 0x123456);
    want_fog = 1;
    for (i = 0; i < 100; i++) {
        pm2_vertex a = rv(), b = rv(), c = rv();
        draw(&a, &b, &c);
    }
    pm2_3d_fog(0, 0);
    want_fog = 0;
    pm2_3d_smooth(0);
    want_flat = 1;
    for (i = 0; i < 100; i++) {
        pm2_vertex a = rv(), b = rv(), c = rv();
        draw(&a, &b, &c);
    }
    pm2_3d_smooth(1);
    want_flat = 0;
    /* textures: maps and texels, the scale, the wraps, perspective or not */
    memset(&t, 0, sizeof t);
    t.base = 2u << 20, t.fmt = PM2_TF_8888, t.lw = 7, t.lh = 5;
    for (k = 0; k < 12; k++) {
        static const int wraps[3] = { PM2_WRAP_REPEAT, PM2_WRAP_MIRROR, PM2_WRAP_CLAMP };
        t.wrap_s = wraps[k % 3], t.wrap_t = wraps[(k + 1) % 3];
        pm2_3d_st_texels = (k >> 2) & 1;
        pm2_3d_st_mul = pm2_3d_st_texels ? 1.0f / 4096.0f : 0.5f;
        pm2_3d_st_bias = k & 1 ? 0.5f : 0.0f;
        pm2_3d_persp = k < 8 ? 1 : 0;
        pm2_3d_texture(&t);
        want_t = t, want_tex = 1;
        for (i = 0; i < 100; i++) {
            pm2_vertex a = rv(), b = rv(), c = rv();
            if (!pm2_3d_persp && i & 1)
                a.q = b.q = c.q = 1.0f;         /* (affine: the TextureAddressMode without perspective) */
            if (t.wrap_s == PM2_WRAP_CLAMP)
                a.u = b.u = c.u = 0.3f;         /* (clamped coordinates aren't shifted: keep them small) */
            if (t.wrap_t == PM2_WRAP_CLAMP)
                a.v = b.v = c.v = 0.6f;
            draw(&a, &b, &c);
            if (!pm2_3d_persp)
                CHECK_EQ(reg(PM2_TEXTURE_ADDR_MODE),
                         (a.q != b.q || a.q != c.q) ? 3u : 1u);
        }
    }
    want_tex = 0;
    pm2_3d_persp = 1, pm2_3d_st_texels = 0, pm2_3d_st_mul = 1, pm2_3d_st_bias = 0;
    pm2_3d_texture(NULL);
    /* culling: the draw's reject bit for 1, not for 2 */
    pm2_3d_cull(1);
    {
        pm2_vertex a = rv(), b = rv(), c = rv();
        draw(&a, &b, &c);
        CHECK(reg(PM2_DRAW_TRIANGLE) & PM2_RENDER_REJECT_NEGATIVE);
        pm2_3d_cull(2);
        draw(&a, &b, &c);
        CHECK_EQ(reg(PM2_DRAW_TRIANGLE) & PM2_RENDER_REJECT_NEGATIVE, 0);
        CHECK(reg(PM2_DELTA_MODE) & PM2_DM_BACKFACE_CULL);
        pm2_3d_cull(0);
        b = a;
        b.x += 1;
        c = a;
        c.x += 2;                               /* (no area: skipped) */
        i = draws;
        CHECK_EQ(pm2_tri(&a, &b, &c), 1);
        CHECK_EQ(draws, i);
    }
    CHECK(checked > 3000);
    CHECK_EQ(overruns, 0);
    /* the engine dead: nothing sent */
    pm2_dead = 1;
    i = nlog;
    {
        pm2_vertex a = rv(), b = rv(), c = rv();
        CHECK_EQ(pm2_tri(&a, &b, &c), -1);
    }
    CHECK_EQ(nlog, i);
    pm2_dead = 0;
    pm2_3d_end();
}

static void test_clear(void)
{
    int fills = 0, i;
    setup();
    small_room = 0;
    CHECK_EQ(pm2_3d_target(0x1000, 640, 16, 640, 480), 0);
    CHECK_EQ(pm2_3d_zbuf(1u << 20, 640, 0), 0);
    CHECK_EQ(pm2_3d_begin(), 0);
    nlog = 0;
    pm2_3d_clear(1, 0x1234, 1, 0x5678);
    for (i = 0; i < nlog; i++)
        fills += log_regs[i] == PM2_RENDER;
    CHECK_EQ(fills, 2);
    CHECK_EQ(reg(PM2_FB_WINDOW_BASE), 0x1000u / 2u);       /* (the target's base back after the localbuffer's fill) */
    CHECK_EQ(reg(PM2_FB_READ_PIXEL), 1);
    CHECK_EQ(reg(PM2_FB_BLOCK_COLOR), 0x56785678u);
    {
        int last = -1, wait = 0;
        for (i = 0; i < nlog; i++)
            if (log_regs[i] == PM2_RENDER)
                last = i;
        for (i = last + 1; i < nlog; i++)
            wait |= log_regs[i] == PM2_WAIT_FOR_COMPLETION;
        CHECK(wait);                                        /* (TI 5.5: before the localbuffer is read again) */
    }
    CHECK_EQ(reg(PM2_RENDER) & PM2_RENDER_FAST_FILL, PM2_RENDER_FAST_FILL);
    CHECK_EQ(reg(PM2_SCISSOR_MAX_XY), 480u << 16 | 640u);
    CHECK_EQ(reg(PM2_FB_HARD_WRITE_MASK), 0xFFFFFFFFu);
    /* A rectangle under a scissor, masks, with a texture on: the scissor is the rectangle during the fills and put
       back, texturing off during them (TI 5.8.7) and back, the masks as given and the 3D one back */
    {
        pm2_texture t;
        int render_at = -1, tex_off = 0, tam_after = 0;
        memset(&t, 0, sizeof t);
        t.base = 1u << 21, t.fmt = PM2_TF_565, t.lw = 6, t.lh = 6;
        pm2_3d_texture(&t);
        pm2_3d_clip(10, 20, 300, 200);
        pm2_3d_write_mask(0x07E007E0u);
        nlog = 0;
        pm2_3d_clear_rect(16, 24, 100, 90, 1, 0xF800, 0xF800, 1, 0x8000, 0x8000);
        for (i = 0; i < nlog; i++) {
            if (log_regs[i] == PM2_RENDER && render_at < 0) {
                render_at = i;
                CHECK_EQ(log_vals[i] & PM2_RENDER_FAST_FILL, PM2_RENDER_FAST_FILL);
            }
            if (log_regs[i] == PM2_TEXTURE_ADDR_MODE)
                (render_at < 0 ? (void)(tex_off = log_vals[i] == 0) : (void)(tam_after = (int)log_vals[i]));
            if (log_regs[i] == PM2_FB_HARD_WRITE_MASK && render_at < 0 && log_vals[i] != 0xF800F800u)
                CHECK_EQ(log_vals[i], 0x80008000u);         /* (the localbuffer's fill: the stencil bit alone) */
        }
        CHECK(render_at > 0);
        CHECK(tex_off);
        CHECK_EQ(tam_after & 1, 1);
        CHECK_EQ(reg(PM2_SCISSOR_MIN_XY), 20u << 16 | 10u);
        CHECK_EQ(reg(PM2_SCISSOR_MAX_XY), 200u << 16 | 300u);
        CHECK_EQ(reg(PM2_FB_HARD_WRITE_MASK), 0x07E007E0u);
        CHECK_EQ(reg(PM2_FB_BLOCK_COLOR), 0x80008000u);
        pm2_3d_texture(NULL);
    }
    pm2_3d_end();
    small_room = 1;
}

static void test_tex_layout(void)
{
    pm2_texture t;
    uint8_t src[64];
    int i;
    setup();
    memset(&t, 0, sizeof t);
    t.fmt = PM2_TF_8888, t.lw = 8, t.lh = 8;
    CHECK_EQ(pm2_tex_stride(&t), 256);
    CHECK_EQ(pm2_tex_bytes(&t), 256u * 256u * 4u);
    t.lw = 3;                                   /* (8 texels: TI's least width, 32) */
    CHECK_EQ(pm2_tex_stride(&t), 32);
    t.fmt = PM2_TF_CI4, t.lw = 4, t.lh = 1, t.base = 0x100000;
    CHECK_EQ(pm2_tex_bytes(&t), 32u);           /* (32 texels of 4 bits a row, 2 rows) */
    for (i = 0; i < 16; i++)
        src[i] = (uint8_t)(0x10 * (i & 15) + (15 - (i & 15)));
    memset(vram + 0x100000, 0xEE, 64);
    CHECK_EQ(pm2_tex_load(&t, src), 0);
    CHECK_EQ(vram[0x100000], src[0]);           /* (row 0: 8 bytes of its 16 texels) */
    CHECK_EQ(vram[0x100000 + 7], src[7]);
    CHECK_EQ(vram[0x100000 + 8], 0xEE);         /* (the stride's rest untouched) */
    CHECK_EQ(vram[0x100000 + 16], src[8]);      /* (row 1 at the stride: 32 texels, 16 bytes) */
    pm2_tex_ci4_high = 1;
    CHECK_EQ(pm2_tex_load(&t, src), 0);
    CHECK_EQ(vram[0x100000], (uint8_t)(src[0] << 4 | src[0] >> 4));
    pm2_tex_ci4_high = 0;
    {
        /* a Sync before a texture write only when something was queued since the last (a chain's levels: one) */
        int k, syncs = 0;
        nlog = 0;
        CHECK_EQ(pm2_tex_load(&t, src), 0);
        CHECK_EQ(pm2_tex_load(&t, src), 0);
        for (k = 0; k < nlog; k++)
            syncs += log_regs[k] == PM2_SYNC;
        CHECK_EQ(syncs, 0);                     /* (the loads above already synced, nothing queued since) */
        CHECK_EQ(pm2_fifo_wait(1), 0);          /* (something queued) */
        nlog = 0;
        CHECK_EQ(pm2_tex_load(&t, src), 0);
        CHECK_EQ(pm2_tex_load(&t, src), 0);
        for (k = 0, syncs = 0; k < nlog; k++)
            syncs += log_regs[k] == PM2_SYNC;
        CHECK_EQ(syncs, 1);
    }
    {
        /* the software reset: ResetStatus written, the engine alive again, the FIFO's room read afresh */
        int k, wrote = 0;
        int mem = -1;
        pm2_dead = 1, nlog = 0;
        pm2_bios_mem_config = 0xa6002021u, pm2_bios_boot = 0x20, pm2_bios_mem_known = 1;
        CHECK_EQ(pm2_soft_reset(), 0);
        CHECK_EQ(pm2_dead, 0);
        for (k = 0; k < nlog; k++) {
            wrote += log_regs[k] == PM2_R0_RESET_STATUS;
            if (log_regs[k] == PM2_R0_MEM_CONFIG)
                mem = (int)k;
        }
        CHECK_EQ(wrote, 1);
        CHECK_EQ(pm2_quiet, 0);
        CHECK(mem >= 0 && log_vals[mem] == 0xa6002021u);     /* (the BIOS's timings after the reset's) */
        pm2_bios_mem_known = 0;
    }
    t.fmt = PM2_TF_565, t.lw = 12;              /* (above 2048) */
    CHECK_EQ(pm2_tex_load(&t, src), -1);
    t.lw = 11, t.lh = 11, t.base = 3u << 20;    /* (8 MB past the 4) */
    CHECK_EQ(pm2_tex_load(&t, src), -1);
    t.lw = t.lh = 2, t.base = 1;                /* (not on a texel) */
    CHECK_EQ(pm2_tex_load(&t, src), -1);
    t.fmt = 99;
    CHECK_EQ(pm2_tex_bits(t.fmt), 0);
}

/* TI 5.10.1: reads turned on (blending after an opaque pass, the depth test after none) are followed by a
   WaitForCompletion before the next primitive; not again while they stay on. The localbuffer patched: LBReadMode bit 19,
   its block fill's FBReadMode bit 18. */
static int wait_after(uint32_t reg, uint32_t bit)
{
    int i, seen = -1;
    for (i = 0; i < nlog; i++) {
        if (log_regs[i] == reg && (log_vals[i] & bit))
            seen = i;
        if (seen >= 0 && log_regs[i] == PM2_WAIT_FOR_COMPLETION)
            return 1;
        if (seen >= 0 && log_regs[i] == PM2_DRAW_TRIANGLE)
            return 0;
    }
    return 0;
}

static void test_read_hazard(void)
{
    pm2_vertex a = { 10, 10, 0.5f, 1, 0xFF808080u, 1, 0, 0 }, b = { 100, 12, 0.5f, 1, 0xFF808080u, 1, 1, 0 };
    pm2_vertex c = { 30, 90, 0.5f, 1, 0xFF808080u, 1, 0, 1 };
    int i, waits;
    setup();
    small_room = 0;
    CHECK_EQ(pm2_3d_target(0x1000, 640, 16, 640, 480), 0);
    CHECK_EQ(pm2_3d_zbuf(1u << 20, 640, 0), 0);
    CHECK_EQ(pm2_3d_begin(), 0);
    CHECK_EQ(pm2_tri(&a, &b, &c), 0);           /* (opaque) */
    nlog = 0;
    pm2_3d_blend(1, PM2_BLEND_TI_BLEND);
    CHECK_EQ(pm2_tri(&a, &b, &c), 0);
    CHECK(wait_after(PM2_FB_READ_MODE, PM2_FBRM_READ_DEST));
    nlog = 0;
    pm2_3d_blend(1, PM2_BLEND_TI_PREMULT);      /* (reads already on: no wait) */
    CHECK_EQ(pm2_tri(&a, &b, &c), 0);
    for (i = waits = 0; i < nlog; i++)
        waits += log_regs[i] == PM2_WAIT_FOR_COMPLETION;
    CHECK_EQ(waits, 0);
    nlog = 0;
    pm2_3d_depth(1, PM2_Z_LESS, 1);             /* (the localbuffer's reads on) */
    CHECK_EQ(pm2_tri(&a, &b, &c), 0);
    CHECK(wait_after(PM2_LB_READ_MODE, PM2_LBRM_READ_DEST));
    /* a clear: the target's reads on again before its wait */
    nlog = 0;
    pm2_3d_clear_rect(0, 0, 64, 64, 1, 0, 0xFFFF, 1, 0xFFFF, 0xFFFF);
    {
        int last_read = -1, wait = -1;
        for (i = 0; i < nlog; i++) {
            if (log_regs[i] == PM2_FB_READ_MODE)
                last_read = i;
            if (log_regs[i] == PM2_WAIT_FOR_COMPLETION)
                wait = i;
        }
        CHECK(last_read >= 0 && wait > last_read);
        CHECK(log_vals[last_read] & PM2_FBRM_READ_DEST);
    }
    /* the localbuffer patched */
    pm2_3d_lb_patch = 1;
    nlog = 0;
    pm2_3d_depth(1, PM2_Z_LESS, 1);
    CHECK(reg(PM2_LB_READ_MODE) & PM2_LBRM_PATCH);
    nlog = 0;
    pm2_3d_clear_rect(0, 0, 64, 64, 0, 0, 0xFFFF, 1, 0xFFFF, 0xFFFF);
    {
        int patched = 0;
        for (i = 0; i < nlog; i++)
            patched |= log_regs[i] == PM2_FB_READ_MODE && (log_vals[i] & PM2_FBRM_PATCH);
        CHECK(patched);
    }
    pm2_3d_lb_patch = 0;
    pm2_3d_end();
    small_room = 1;
}

/* A fixed sequence of fans under every combination of texture, fog, flat shading, depth and culling: its writes
   hashed. stream_golden is what the layer sent before the vertex stores were reused (2026-12-14, dd50e9d's tri.c) */
static uint32_t stream_run(void)
{
    pm2_texture t;
    int combo, k, i;
    setup();
    small_room = 0;
    rng = 777;
    CHECK_EQ(pm2_3d_target(0, 640, 16, 640, 480), 0);
    CHECK_EQ(pm2_3d_zbuf(1u << 20, 640, 0), 0);
    CHECK_EQ(pm2_3d_begin(), 0);
    memset(&t, 0, sizeof t);
    t.base = 2u << 20, t.fmt = PM2_TF_565, t.lw = 6, t.lh = 5, t.wrap_s = PM2_WRAP_REPEAT, t.wrap_t = PM2_WRAP_MIRROR;
    stream_hash = 2166136261u, hashing = 1;
    for (combo = 0; combo < 32; combo++) {
        pm2_3d_texture(combo & 1 ? &t : NULL);
        pm2_3d_fog(combo & 2 ? 1 : 0, 0x123456);
        pm2_3d_smooth(!(combo & 4));
        pm2_3d_depth(combo & 8 ? 1 : 0, PM2_Z_LESS, 1);
        pm2_3d_cull(combo & 16 ? 1 : 0);
        want_tex = combo & 1, want_fog = (combo & 2) != 0, want_flat = (combo & 4) != 0, want_t = t;
        for (k = 0; k < 24; k++) {
            pm2_vertex v[6];
            for (i = 0; i < 6; i++)
                v[i] = rv();
            if (k & 1)
                for (i = 0; i < 6; i++)
                    v[i].argb = 0xFFFFFFFFu, v[i].q = 1.0f, v[i].f = 1.0f;     /* (one colour: GLQuake's walls) */
            for (i = 1; i + 1 < 6; i++)
                draw(&v[0], &v[i], &v[i + 1]);
        }
    }
    hashing = 0;
    want_tex = want_fog = want_flat = 0;
    pm2_3d_texture(NULL), pm2_3d_fog(0, 0), pm2_3d_smooth(1), pm2_3d_depth(0, PM2_Z_LESS, 0), pm2_3d_cull(0);
    return stream_hash;
}

/* The reuse switch off: the stream word for word as before (the hash of dd50e9d's layer). On: the same writes but
   the stores' (none but the vertices' slots differ: the hash of everything else the same), every triangle's three
   vertices the same (in an order the Delta treats alike), and a fan sending about one vertex a triangle. */
static void test_stream(void)
{
    uint32_t h, other_off, words_off, words_on;
    pm2_3d_reuse = 0;
    recording = 1, nrec = 0, other_hashing = 1, other_hash = 2166136261u;
    words_off = pm2_3d_words;
    h = stream_run();
    words_off = pm2_3d_words - words_off;
    other_off = other_hash;
    CHECK_EQ(h, 0x6737f310u);
    CHECK(nrec > 2000);
    pm2_3d_reuse = 1;
    recording = 0, nrec = 0, rec_bad = 0, reordered = 0, other_hash = 2166136261u;
    words_on = pm2_3d_words;
    (void)stream_run();
    words_on = pm2_3d_words - words_on;
    other_hashing = 0, recording = -1;
    CHECK_EQ(rec_bad, 0);
    CHECK_EQ(other_hash, other_off);
    CHECK(reordered > 100);                     /* (fans: the stores taken out of order) */
    CHECK(words_on * 10u < words_off * 6u);     /* (random fans, half of them one colour: under 60% of the words) */
    printf("test_stream: %lu words without reuse, %lu with (%lu triangles reordered)\n", (unsigned long)words_off,
           (unsigned long)words_on, (unsigned long)reordered);
}

/* The fence: one pixel at the slot (its base the frame buffer's for the fill, the scissor that pixel, texturing off
   meanwhile), the value in both halves at 16 bits; afterwards every register as before but the fill's own */
static void test_fence(void)
{
    static uint32_t before[0x10000 / 4], at[0x10000 / 4];
    pm2_texture t;
    int i, first, renders = 0;
    setup();
    small_room = 1;
    CHECK_EQ(pm2_3d_target(0x96000u, 640, 16, 640, 480), 0);
    CHECK_EQ(pm2_3d_zbuf(0x12C000u, 640, 0), 0);
    CHECK_EQ(pm2_3d_begin(), 0);
    memset(&t, 0, sizeof t);
    t.base = 2u << 20, t.fmt = PM2_TF_CI8, t.lw = 6, t.lh = 6, t.lut = 1;
    pm2_3d_texture(&t);
    pm2_3d_blend(1, PM2_BLEND_TI_BLEND);
    pm2_3d_depth(1, PM2_Z_LEQUAL, 1);
    pm2_3d_clip(10, 20, 300, 400);
    pm2_3d_write_mask(0xF0F0F0F0u);
    memcpy(before, regs, sizeof regs);
    nlog = 0;
    first = nlog;
    CHECK_EQ(pm2_3d_fence(0x1C2000u, 0x12345678u), 0);
    CHECK_EQ(overruns, 0);
    memcpy(at, before, sizeof at);
    for (i = first; i < nlog; i++) {
        at[(log_regs[i] & 0xFFFFu) >> 2] = log_vals[i];
        if (log_regs[i] == PM2_RENDER) {
            renders++;
            CHECK_EQ(at[PM2_FB_WINDOW_BASE >> 2], 0x1C2000u / 2u);
            CHECK_EQ(at[PM2_FB_BLOCK_COLOR >> 2], 0x56785678u);
            CHECK_EQ(at[PM2_SCISSOR_MIN_XY >> 2], 0u);
            CHECK_EQ(at[PM2_SCISSOR_MAX_XY >> 2], 1u << 16 | 1u);
            CHECK_EQ(at[PM2_TEXTURE_ADDR_MODE >> 2] & 1u, 0u);
            CHECK_EQ(at[PM2_FB_HARD_WRITE_MASK >> 2], 0xFFFFFFFFu);
            CHECK_EQ(at[PM2_RECTANGLE_SIZE >> 2], 1u << 16 | 1u);
            CHECK(log_vals[i] & PM2_RENDER_FAST_FILL);
        }
    }
    CHECK_EQ(renders, 1);
    CHECK_EQ(nlog < 4096, 1);
    for (i = 0; i < 0x10000 / 4; i++) {
        const uint32_t off = (uint32_t)i * 4u;
        if (off == PM2_FB_BLOCK_COLOR || off == PM2_RECTANGLE_ORIGIN || off == PM2_RECTANGLE_SIZE || off == PM2_RENDER
            || off == PM2_WAIT_FOR_COMPLETION)
            continue;
        if (regs[i] != before[i])
            CHECK_EQ(regs[i], before[i]);       /* (said with the register's value) */
    }
    /* refused off 3D, or a slot not 8-byte aligned */
    CHECK_EQ(pm2_3d_fence(0x1C2004u, 1), -1);
    pm2_3d_end();
    CHECK_EQ(pm2_3d_fence(0x1C2000u, 1), -1);
    CHECK_EQ(pm2_3d_is_on(), 0);
    pm2_3d_texture(NULL), pm2_3d_blend(0, 0), pm2_3d_depth(0, PM2_Z_LESS, 0), pm2_3d_write_mask(0xFFFFFFFFu);
}

/* The fences' serials: 16-bit reads extended against the issued (across the wrap), junk ignored, done only forward,
   the lag timed from each swap */
static void test_fence_counts(void)
{
    pm2_fences f;
    memset(&f, 0, sizeof f);
    CHECK_EQ(pm2_fence_issue(&f, 100), 1u);
    CHECK_EQ(pm2_fence_issue(&f, 200), 2u);
    CHECK_EQ(pm2_fence_issue(&f, 300), 3u);
    CHECK_EQ(pm2_fence_extend(&f, 2, 16), 2u);
    CHECK_EQ(pm2_fence_extend(&f, 4, 32), 0u);                  /* (ahead of the issued: junk, the done kept) */
    pm2_fence_advance(&f, 2, 450);
    CHECK_EQ(f.done, 2u);
    CHECK_EQ(f.lag_n, 2u);
    CHECK_EQ(f.lag_us, 350u + 250u);
    CHECK_EQ(f.lag_max_us, 350u);
    CHECK_EQ(pm2_fence_extend(&f, 1, 32), 2u);                  /* (behind the seen: junk) */
    pm2_fence_advance(&f, 1, 600);                              /* (back: nothing) */
    CHECK_EQ(f.done, 2u);
    pm2_fence_advance(&f, 9, 500);                              /* (past the issued: the issued) */
    CHECK_EQ(f.done, 3u);
    CHECK_EQ(f.lag_n, 3u);
    CHECK_EQ(f.lag_us, 350u + 250u + 200u);
    /* 16-bit reads across the wrap */
    f.issued = 0x10010u, f.done = 0x1000Cu;
    CHECK_EQ(pm2_fence_extend(&f, 0x000Eu, 16), 0x1000Eu);
    CHECK_EQ(pm2_fence_extend(&f, 0x0010u, 16), 0x10010u);
    CHECK_EQ(pm2_fence_extend(&f, 0xFFFFu, 16), 0x1000Cu);     /* (0xFFFF: before the seen) */
    f.issued = 0x20003u, f.done = 0x1FFFEu;
    CHECK_EQ(pm2_fence_extend(&f, 0xFFFFu, 16), 0x1FFFFu);
    CHECK_EQ(pm2_fence_extend(&f, 0x0002u, 16), 0x20002u);
}

/* The pace a waited-for fence is read at: the shown slot twice a frame (64 polls into each blank, and as it ends),
   never in between; the drawn slot every 128 polls; tight every poll */
static void test_fence_pace(void)
{
    pm2_fence_pace p;
    uint32_t i, reads = 0, in_blank_reads = 0, frames = 0, late = 0, since = 0;
    memset(&p, 0, sizeof p);
    /* (a frame of 2,000 polls, the blank its first 120: as LineCount reads 0 to VbEnd) */
    for (i = 0; i < 20000u; i++) {
        const int blank = i % 2000u < 120u, look = pm2_fence_pace_look(&p, 1, blank, 0);
        frames += i % 2000u == 0;
        if (look) {
            reads++, since = 0;
            in_blank_reads += blank;
        } else if (++since > 2000u)
            late++;
    }
    CHECK_EQ(reads, 20u);                       /* (two a frame) */
    CHECK_EQ(in_blank_reads, 10u);              /* (one in each blank, 64 polls in) */
    CHECK_EQ(late, 0u);                         /* (never a frame without a read) */
    memset(&p, 0, sizeof p);
    for (i = 0, reads = 0; i < 1280u; i++)
        reads += (uint32_t)pm2_fence_pace_look(&p, 0, 0, 0);
    CHECK_EQ(reads, 10u);
    memset(&p, 0, sizeof p);
    for (i = 0, reads = 0; i < 100u; i++)
        reads += (uint32_t)pm2_fence_pace_look(&p, 1, i & 1, 1);
    CHECK_EQ(reads, 100u);
    (void)frames;
}

/* 2D's pictures and images (engine2d.c's stream of BitMaskPattern or Color words) keep to fifo.c's room as the rest
   does: a write past the room last read and reserved is an overrun (PATTACH on bench E, 2026-12-17: mono at 15 and 16
   bits lost its second pass's writes, ErrorFlags bit 0, since the room was remembered, c189cd9) */
static void test_2d_room(void)
{
    static uint8_t bits[(600 / 8) * 300], px[640 * 2 * 100];
    int i, k;
    setup();
    small_room = 1;
    overruns = 0;
    pm2_fifo_forget();
    for (i = 0; i < (int)sizeof bits; i++)
        bits[i] = (uint8_t)rnd(256);
    for (i = 0; i < (int)sizeof px; i++)
        px[i] = (uint8_t)rnd(256);
    for (k = 0; k < 3; k++) {
        const int bpp = k == 0 ? 8 : k == 1 ? 16 : 24;
        CHECK_EQ(pm2_set_target(0, 640 * (bpp / 8), bpp), 0);
        pm2_set_clip(0, 0, 640, 480);
        pm2_mono(10, 20, 600, 300, bits, 600 / 8, 0x1234, 0x5678, 0);         /* (opaque: two passes) */
        pm2_fill(0, 0, 50, 50, 0x42);
        pm2_mono(3, 7, 600, 300, bits, 600 / 8, 0x1234, 0, PM2_MONO_TRANSPARENT);
        pm2_image(0, 0, 640 * 2 / (bpp / 8) / 2, 100, px, 640);
        pm2_fill(0, 0, 50, 50, 0x43);
        CHECK_EQ(pm2_sync(100000u), 0);
    }
    CHECK_EQ(overruns, 0);
}

int unit_main(void)
{
    test_2d_room();
    test_fence_pace();
    test_fence_counts();
    test_stream();
    test_fence();
    test_state();
    test_triangles();
    test_clear();
    test_read_hazard();
    test_tex_layout();
    return 0;
}
