/* warp.h - the WARP setup engine of the G400 (docs/g400-warp.md) and the
 * G200 (docs/g200-warp.md): triangles set up by the chip from
 * floating-point vertices (the pipe in the WARPs' instruction memories;
 * vertices by bus-master DMA, or through the DMA window by the CPU). */
#ifndef MGA_WARP_H
#define MGA_WARP_H
#include "mga/types.h"

/* One vertex as the pipes take it (Mesa's mga vertex). */
typedef struct {
    float    x, y;      /* pixels, with the subpixel offset WARP_SUBPIXEL_X/Y added */
    float    z;         /* 0..1 of the depth buffer's range */
    float    rhw;       /* 1/w */
    uint32_t bgra;      /* colour: blue in the low byte, alpha in the top */
    uint32_t spec;      /* specular colour (BGR) and the fog factor in the top byte (255: no fog) */
    float    u0, v0;    /* map 0, not divided by w (1.0 = one texture width) */
    float    u1, v1;    /* map 1 (WARP_T2 pipes) */
} mga_wvtx;

#define WARP_SUBPIXEL_X (-0.5f)     /* Mesa's mga driver's offsets */
#define WARP_SUBPIXEL_Y (-0.375f)

/* Pipe flags (Linux's mga_drm.h numbers the pipes by them). */
enum { WARP_F = 1, WARP_A = 2, WARP_S = 4, WARP_T2 = 8 };

/* 1 when the chip has a WARP this HAL drives: the G400 family, and the
 * G200 unless warp_g200 is 0 (docs/g200-warp.md). The G200 has pipes 0-7
 * only (no WARP_T2) and no sequencer (warp_reserve_seq returns NULL). */
int  warp_available(void);
extern int warp_g200;
/* The pipe loaded and started (loaded only if another one is in the
 * instruction memories). 0, or -1 when the WARP did not start: then
 * nothing may be sent (a WARP that takes no vertices stalls the bus). */
int  warp_select(int pipe);
/* WR54/WR62 (map 0) and WR52/WR60 (map 1), or the G200's WR24/WR34 (map
 * 0 only): TEXWIDTH/TEXHEIGHT values for the pipe's texture scaling, 0 for
 * none. */
void warp_tex_sizes(uint32_t w0, uint32_t h0, uint32_t w1, uint32_t h1);
/* A map's size for the WARP: TEXWIDTH and TEXHEIGHT as Mesa's mga driver
 * writes them (tw = log2 + 11 on a G400, + 28 on a G200; rfw = 2 - log2:
 * the microcode scales the TMRs it writes by them) and the pipe's WR
 * registers (WR54/WR62 on the G400, WR24/WR34 on the G200). Map 1 (the
 * G400 only) is written through TEXCTL2.map1; texctl2 is TEXCTL2's value
 * without it. */
void warp_tex(int map, int log2w, int log2h, uint32_t texctl2);
/* n vertices, three a triangle: into the DMA buffer (sent when it fills or
 * before the next register write), or through the DMA window in vertex
 * mode. 0, or -1 when the chip stopped taking them (the rest is not sent;
 * the WARP is suspended and the engine reset). */
int  warp_vertices(const mga_wvtx *v, int n);
/* The same without a copy: room for n vertices (whole triangles) in the DMA
 * stream, where the caller writes each one's dwords (*dwords of them: 8, or
 * 10 for the T2 pipes, in mga_wvtx's order) and then calls warp_commit(n).
 * NULL when there is no stream (warp_vertices then). */
uint32_t *warp_reserve(int n, int *dwords);
void warp_commit(int n);
/* A strip (fan 0) or fan (fan 1) of n vertices by the WARPs' sequencer, as
 * GL_TRIANGLE_STRIP and GL_TRIANGLE_FAN make triangles of them (any
 * winding: the WARPs cull nothing): room for them in the DMA stream, 8
 * dwords each (10 for the T2 pipes), then warp_commit_seq(n). NULL as
 * warp_reserve: the caller sends triangles. */
uint32_t *warp_reserve_seq(int fan, int n, int *dwords);
void warp_commit_seq(int n);
/* Diagnostic: a list of DMAPAD packets (up to the list's size) fetched by
 * the primary channel; its bytes, and the ticks of tsc() it took in *ticks. */
uint32_t warp_dma_bandwidth(uint32_t bytes, uint64_t (*tsc)(void), uint64_t *ticks, void (*flush)(void));
/* Diagnostic: ntris copies of triangle t in one batch, caches flushed, then
 * the ticks from the kick to the fetch's end (*fetch) and the engine idle
 * (*done). The number of triangles sent, or -1. */
int warp_dma_vertex_bandwidth(const mga_wvtx *t, int ntris, uint64_t (*tsc)(void), uint64_t *fetch, uint64_t *done,
                              void (*flush)(void));
/* The DMA stream's fetches by AGP cycles (PRIMEND/SECEND bit 1): set when
 * the rings are write-combining and AGP is on. warp_pre_kick, EXPERIMENT
 * (WARPTRI): called before each kick. */
extern int warp_agp_xfer;
extern void (*warp_pre_kick)(void);
/* The DMA window back in general-purpose mode, the WARP suspended (before
 * the engine is used without it, or by another program). */
void warp_stop(void);
/* After a fault: the command stream and the WARP forgotten without waiting
 * for the chip (the caller resets the engine next). */
void warp_abort(void);
/* Triangles and failures since start-up; DMA kicks (warp_dma_kicks) when the
 * vertices go by bus mastering; strips and fans sent whole (warp_seqs, of
 * them warp_seqs_t2 by the T2 pipes). */
extern uint32_t warp_tris, warp_failures, warp_dma_kicks, warp_seqs, warp_seqs_t2;
/* 1 (the default): vertices by bus-master DMA from conventional memory when
 * the port can provide it (primary DMA in vertex mode); 0: through the DMA
 * window by the CPU. Read at the first warp_select. */
extern int warp_use_dma;
/* 1 (default): write-combining rings fetched by AGP cycles when GLOS gives
 * them (GLOS's DRAW CACHE, docs/g400-warp.md); 0: cached rings, PCI cycles. The
 * G200 keeps cached rings and PCI unless warp_agp_rate is set (its AGP drew
 * nothing on the real card: docs/g200-warp.md). */
extern int warp_use_agp;
/* With AGP: 0 (default) the fastest rate the card and the bridge both have,
 * but 1x on an Intel 440BX (its 2x corrupted the WARPs' state on bench-g400's
 * IBM 300PL); 1 or 2 at most 1x or 2x. warp_agp_rate_on: the rate AGP last
 * ran at (0: it was never on). */
extern int warp_agp_rate, warp_agp_rate_on;
extern uint32_t warp_ring_bytes;        /* the rings' size at most (256 KB) */
extern uint32_t warp_kick_bytes;        /* vertex bytes between kicks (6 KB) */
extern int warp_list_div;               /* the list's share of the rings' block: 1/warp_list_div (8) */
/* What dma_setup got: 0 no rings, 1 cached (PCI), 2 write-combining (PCI),
 * 3 write-combining by AGP, each 4 more (5, 6, 7) when the rings are in an XMS
 * block (warp_ring_mem), and 8 more again (14, 15) for write-through in place of
 * write-combining (an XMS block's alone: GLOS 2.45 on a CPU without the PAT,
 * docs/g400-warp.md "Write-through"); and their size. */
extern int warp_ring_mode;
extern uint32_t warp_ring_kb;
extern int warp_wc_status;              /* write-combining rings: 0 not asked, 1 given, -1 no memory (DOS's, then XMS's), -2 refused */
                                        /* (2: an XMS block's write-through given in their place) */
/* Where the rings may live (docs/g400-warp.md, "Memory"): WARP_MEM_AUTO (the
 * default) conventional memory, and an XMS block where DOS has no room for them
 * (sys.h's sys_xms_alloc: a game that leaves too little, Car & Driver);
 * WARP_MEM_DOS conventional memory alone (as before 2026-12-25); WARP_MEM_XMS an
 * XMS block alone (tests). Glide: dma_mem=auto|dos|xms; DOS-GL: DGL_DMA_MEM (the
 * DJGPP port's sys_dma_mem_env, read while this is WARP_MEM_AUTO). Read when the
 * rings are set up: the first warp_select, and the first after warp_release. */
enum { WARP_MEM_AUTO, WARP_MEM_DOS, WARP_MEM_XMS };
extern int warp_dma_mem;
extern int warp_ring_mem;               /* where the rings came from: 0 none, WARP_MEM_DOS or WARP_MEM_XMS */
/* Rings in an XMS block given back (their DMA halted first: abandoned, and the
 * engine reset if it was still fetching), so that the next warp_select sets
 * rings up again: at a window's close, after warp_stop (Glide's), and on a
 * fault. Conventional memory's rings stay the program's, as before. The ports
 * give the block back themselves at exit and on a fault (sys_xms_alloc). */
void warp_release(void);
/* DMAPAD writes just before the start (Linux's mga DRM writes three: "Padding
 * required due to hardware bug"). */
extern int warp_start_pads;
/* 1: the G400's pipes run from memory with microcode caching, as Linux's DRM
 * (a switch is register writes in the stream: no load, no reset, no wait);
 * 0 (the HAL's default; DOS-GL sets 1): loaded into the instruction memories.
 * Not the G200. Read at each warp_select. warp_uc_switches counts the
 * switches made in the stream: callers' register caches are stale after one. */
extern int warp_ucode_cache;
extern uint32_t warp_uc_switches;
/* 1 (the default): a soft reset (engine_reset) before each load of the
 * instruction memories; 0 only for experiments. */
extern int warp_reset_before_load;
/* 1: each switch in the stream (either way) waits for the engine first (engine_sync), with no reset and no load
 * (DOS-GL's DGL_WARPDRAIN=1; an experiment for bench A's Duke stalls: docs/g400-warp.md). 0, the default: no wait. */
extern int warp_switch_drain;
/* The DMA's waits (a kick's for room, a flush's, vertex room) give up at 1 s, or as soon as the stream has made no
 * progress (PRIMADDRESS and SECADDRESS unchanged) for warp_stall_ms with the drawing engine busy: a stall, recovered
 * as at the limit (a soft reset; the next start loaded). 0: 100 ms, the default; 1000 or more: the 1 s limit alone, as
 * before 2026-12-29. DOS-GL: DGL_WARPSTALL_MS. warp_stalls counts the waits so given up (each a warp_failures too). */
extern int warp_stall_ms;
extern uint32_t warp_stalls;
/* The last start: STATUS at warp_select, before the start and after it,
 * then WARP0's and WARP1's instruction addresses (WIADDRNB, WIADDRNB1). */
extern uint32_t warp_diag[6];
#ifdef MGA_WARP_DIAG
/* WARPDIAG=1 builds (gl/Makefile): the first failure's state (warp.c's diag_fail), for the stream that stops after
 * pipe switches (docs/g400-warp.md): [0] failures, [1] where (1 a kick's wait for room, 2 a flush's wait, 3 vertex
 * room, 4 a start, 5 the DMA window's FIFO), [2] STATUS, [3] PRIMADDRESS and [4] the last kick's end and [5] PRIMEND
 * (bytes into the list), [6] SECADDRESS and [7] SECEND (bytes into the vertex ring), [8] WIADDRNB, [9] WIADDRNB1,
 * [10] the last in-stream switch's end (bytes into the list; FFFFFFFF once the list has started again since), [11]
 * kicks since that switch, [12] switches so far, [13] the pipe, [14] DWGSYNC, [15] kicks so far, [16] how long the
 * wait had lasted (ms; sites 1-3). */
#define WARP_FAIL_DIAG_N 17
extern uint32_t warp_fail_diag[WARP_FAIL_DIAG_N];
#endif

#endif
