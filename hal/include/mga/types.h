/* types.h - fixed-width types shared by the HAL and its clients.
 * Open Watcom, DJGPP and host gcc all provide <stdint.h>. */
#ifndef MGA_TYPES_H
#define MGA_TYPES_H
#include <stdint.h>
#include <stddef.h>

#if defined(__WATCOMC__) || defined(__GNUC__)
#  define MGA_INLINE static inline
#else
#  define MGA_INLINE static
#endif

/* MGA_HOT: a function on the drawing paths a game runs for every vertex, draw or bind. Under DJGPP they go to one
 * section, .text.hot, which the linker places together after all other code (its script: every .text, then every
 * .text.*): the Pentium III's 16 KB instruction cache then holds them without their colliding with each other
 * wherever they are defined (GLQuake on the P3's 7500 lost 6% when X1/X2's code moved them about: the vertex
 * stage's instruction-cache misses doubled; gl/docs/dx7.md). */
#if defined(__GNUC__) && defined(MGA_DJGPP)
#  define MGA_HOT __attribute__((section(".text.hot")))
#else
#  define MGA_HOT
#endif
/* MGA_NOINLINE: a rare case kept out of a hot function's body (GCC; Open Watcom decides for itself). */
#if defined(__GNUC__)
#  define MGA_NOINLINE __attribute__((noinline))
#  define MGA_UNLIKELY(x) __builtin_expect(!!(x), 0)
#else
#  define MGA_NOINLINE
#  define MGA_UNLIKELY(x) (x)
#endif

/* MGA_COLD: code no drawing path runs (a GLOS window's present and resync: rg/device.h's RG_COLD), out of line and,
 * under DJGPP, after all other code (the linker script's *(.ro*) comes after every .text and .text.* section: DOS-GL's
 * DGL_COLD, gl_state.h), so adding it moves no other function: GLQuake's speed moves 1-3% with code layout alone. */
#if defined(__GNUC__) && defined(MGA_DJGPP)
#  define MGA_COLD __attribute__((noinline, section(".rodata.dgl_cold")))
#elif defined(__GNUC__)
#  define MGA_COLD __attribute__((noinline))
#else
#  define MGA_COLD
#endif

/* MGA_COLD_ONCE: MGA_COLD code that runs once (an open, a close, a context's first tables), on demand (a query, a
 * read-back) or never (a recovery), and that no hot function of its own file calls, directly or through other cold
 * code (GCC's -fipa-ra shapes a caller's registers by its callee's: a callee built otherwise changes its callers),
 * built for size (W5, RetroGPU's docs/glwin-w5.md, "Layout"): the cold code shorter, every hot function as it was. */
#if defined(__GNUC__) && defined(MGA_DJGPP)
#  define MGA_COLD_ONCE __attribute__((noinline, section(".rodata.dgl_cold"), optimize("Oz")))
#else
#  define MGA_COLD_ONCE MGA_COLD
#endif

/* MGA_NOIPA: an MGA_COLD function that a hot one of its own file calls in an extern function's place, kept out of GCC's
 * interprocedural work (-fipa-ra, its local calling conventions), so that the caller is compiled as it was for the
 * extern call: its code byte for byte but the call's target (warp.c's stall_start and stall_now, sys_time_us's place in
 * the DMA's waits). */
#if defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 8
#  define MGA_NOIPA __attribute__((noipa))
#else
#  define MGA_NOIPA
#endif

/* ... and read-only data that only such code reads (the device's window hooks: rg/device.h), there too */
#if defined(__GNUC__) && defined(MGA_DJGPP)
#  define MGA_COLD_DATA __attribute__((section(".rodata.dgl_cold_data")))
#else
#  define MGA_COLD_DATA
#endif
/* ... a string literal there (DJGPP puts literals in .text, among the drawing paths' code: rg/glwin.h's RG_COLD_STR),
 * and state only such code keeps, zero at start, after all .data and before .bss (the DJGPP port's clock's way), so
 * the drawing paths' statics keep their places */
#if defined(__GNUC__) && defined(MGA_DJGPP)
#  define MGA_COLD_STR(s) (__extension__({ static const char mga_cold_str_[] MGA_COLD_DATA = s; mga_cold_str_; }))
#  define MGA_COLD_BSS __attribute__((section(".bss.dgl_cold")))
#else
#  define MGA_COLD_STR(s) (s)
#  define MGA_COLD_BSS
#endif

/* Ten NULs, for a literal shortened in a function's file outside the cold code: padded to its old size, as DJGPP keeps
 * literals in .text among the code, and a shorter one would move every function after it (rg_error's reasons made to
 * fit its 160 bytes, 2026-12-29). A format string so padded is checked up to its first NUL: -Wformat-contains-nul off
 * around it. */
#define MGA_NUL10 "\0\0\0\0\0\0\0\0\0\0"

#define MGA_ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define MGA_UNUSED(x) ((void)(x))

#endif
