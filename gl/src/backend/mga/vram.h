/* vram.h - the Matrox back end's texture heap (vram.c), apart from mga_be.h
 * so the host's unit test needs no HAL headers. */
#ifndef DGL_MGA_VRAM_H
#define DGL_MGA_VRAM_H
#include <stdint.h>

void     dgl_vram_init(uint32_t start, uint32_t end);
/* Two regions, [start1, end1) below [start2, end2) (end1 <= start2): the gap between them a used block that is never
 * freed, so free blocks either side never merge across it. An empty region is left out. */
void     dgl_vram_init2(uint32_t start1, uint32_t end1, uint32_t start2, uint32_t end2);
int      dgl_vram_alloc(uint32_t size, uint32_t *off);     /* 0 ok, -1 out of memory */
void     dgl_vram_free(uint32_t off);
uint32_t dgl_vram_used(void);
int      dgl_vram_blocks(void);
uint32_t dgl_vram_largest_free(void);
int      dgl_vram_retire(uint32_t off);   /* free after the next sync; -1 = list full, sync first */
int      dgl_vram_retired(void);           /* blocks waiting for a sync */
void     dgl_vram_sync_done(void);         /* the engine is idle: free the retired blocks */
/* Segments: the work queued between two points the card's progress is known at. Drawing and retiring stamp
 * dgl_vram_seg (the open one); a swap closes it (dgl_vram_close_seg: its number) and, once the card has finished it,
 * dgl_vram_reap frees the blocks retired in it and before. dgl_vram_sync_done finishes them all. */
extern uint32_t dgl_vram_seg, dgl_vram_seg_done;
uint32_t dgl_vram_close_seg(void);
void     dgl_vram_reap(uint32_t done);

#endif
