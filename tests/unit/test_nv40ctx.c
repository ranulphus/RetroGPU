/* test_nv40ctx.c - the NV40 context tables (hal/src/nvidia/ctxnv40.c) against nouveau's generator itself
 * (tools/nv40ctx/ctxnv40.c, unmodified): for each chipset in the tables, the context program word for word, and the
 * image expanded from its runs word for word against the one nv40_grctx_fill writes. A table edited by hand, or a
 * generator changed without `make nv40ctx`, fails here. */
#include "unit.h"
#include "core/gpuobj.h"
#include "nv40.h"
#include "nvidia/ctxnv40.h"
#include <string.h>

static u32 prog[1024];
static int nprog, other;

void nvkm_wr32(struct nvkm_device *d, u32 reg, u32 val)
{
    (void)d;
    if (reg == 0x400324 && val == 0)
        return;
    if (reg == 0x400328 && nprog < 1024) {
        prog[nprog++] = val;
        return;
    }
    other++;
}

void nvkm_wo32(struct nvkm_gpuobj *o, u32 off, u32 val)
{
    if (off + 4 <= o->size)
        o->data[off / 4] = val;
    else
        other++;
}

int unit_main(void)
{
    int c, r;
    CHECK(tnt2_ctxnv40_count >= 1);
    for (c = 0; c < tnt2_ctxnv40_count; c++) {
        const tnt2_ctxnv40 *t = &tnt2_ctxnv40_tab[c];
        struct nvkm_device dev;
        struct nvkm_gpuobj obj;
        u32 size = 0, i, *img;
        int bad = 0;
        dev.chipset = t->chipset;
        nprog = 0, other = 0;
        CHECK_EQ(nv40_grctx_init(&dev, &size), 0);
        CHECK_EQ(other, 0);
        CHECK_EQ(size, t->size);
        CHECK_EQ((unsigned)nprog, t->prog_len);
        for (i = 0; i < t->prog_len && i < (u32)nprog; i++)
            bad += prog[i] != t->prog[i];
        CHECK_EQ(bad, 0);
        obj.size = size;
        obj.data = calloc(size / 4, 4);
        img = calloc(size / 4, 4);
        nv40_grctx_fill(&dev, &obj);
        CHECK_EQ(other, 0);
        bad = 0;
        for (r = 0; r < t->nruns; r++) {
            const tnt2_ctxrun *u = &t->runs[r];
            for (i = 0; i < u->count; i++)
                if ((u32)u->word + i * u->step < size / 4)
                    img[u->word + i * u->step] = u->val;
                else
                    bad++;
        }
        for (i = 0; i < size / 4; i++)
            bad += img[i] != obj.data[i];
        CHECK_EQ(bad, 0);
        free(obj.data);
        free(img);
    }
    return 0;
}
