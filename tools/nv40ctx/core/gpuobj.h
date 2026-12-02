/* tools/nv40ctx/core/gpuobj.h - only what nouveau's ctxnv40.c (beside it, unmodified) needs from nvkm, so it builds
 * on the host: the device's chipset, an object as plain words, and the register and object writes it makes (each
 * user of the generator defines nvkm_wr32 and nvkm_wo32: tools/nv40ctx/gen.c, tests/unit/test_nv40ctx.c). */
#ifndef NV40CTX_GPUOBJ_H
#define NV40CTX_GPUOBJ_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
typedef uint32_t u32;
struct nvkm_device { int chipset; };
struct nvkm_gpuobj { u32 *data; u32 size; };
#define GFP_KERNEL 0
#define ENOMEM 12
#define kmalloc(n, f) malloc(n)
#define kfree(p) free(p)
#define BUG_ON(c) do { if (c) { fprintf(stderr, "BUG_ON %s\n", #c); exit(1); } } while (0)
void nvkm_wr32(struct nvkm_device *d, u32 reg, u32 val);
void nvkm_wo32(struct nvkm_gpuobj *o, u32 off, u32 val);
#endif
