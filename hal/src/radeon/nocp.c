/* nocp.c - the command processor and the 3D engine as a build without them sees them (docs/radeon.md, "The attach"):
 * GLOS's loadable radeon module (`make kmod-radeon`), whose attach draws the desktop by register writes alone. Its
 * chip.c and engine2d.c name cp.c's and tri.c's calls (the ring's packets, 2D after 3D); here the ring never runs and
 * nothing 3D is drawn, so those paths are never taken: radeon_cp_running is 0 and the rest do nothing. cp.c (DOS
 * memory, VDS, the GART, the microcode) and tri.c (FPU code) stay out of the kernel. DOS-GL's and Glide's builds link
 * cp.c and tri.c (libradeon.a) and never this file. */
#include "radeon/radeon.h"

int radeon_cp_running(void) { return 0; }
int radeon_cp_agp, radeon_cp_agp_rate_on;   /* (cp.c's: never AGP here; chip.c's write of the ring's index reads it) */
void radeon_cp_reg(uint32_t reg, uint32_t v) { (void)reg, (void)v; }
void radeon_cp_out(const uint32_t *d, int n) { (void)d, (void)n; }
void radeon_cp_out_parts(const uint32_t *head, int nh, const uint32_t *data, int nd)
{
    (void)head, (void)nh, (void)data, (void)nd;
}
void radeon_cp_flush(void) { }
int radeon_cp_idle_wait(uint32_t timeout_us) { (void)timeout_us; return -1; }
void radeon_cp_stop(void) { }
void radeon_2d_begin(void) { }
void radeon_3d_tex_written(void) { }
