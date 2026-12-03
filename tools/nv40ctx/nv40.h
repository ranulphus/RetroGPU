/* tools/nv40ctx/nv40.h - in place of nvkm's gr/nv40.h for ctxnv40.c: nv44_gr_class as nvkm has it (Linux 6.6,
 * drivers/gpu/drm/nouveau/nvkm/engine/gr/nv40.h, MIT: Copyright Red Hat Inc.) and the generator's two entries. */
#ifndef NV40CTX_NV40_H
#define NV40CTX_NV40_H
static inline int
nv44_gr_class(struct nvkm_device *device)
{
	if ((device->chipset & 0xf0) == 0x60)
		return 1;
	return !(0x0aaf & (1 << (device->chipset & 0x0f)));
}
int  nv40_grctx_init(struct nvkm_device *, u32 *size);
void nv40_grctx_fill(struct nvkm_device *, struct nvkm_gpuobj *);
#endif
