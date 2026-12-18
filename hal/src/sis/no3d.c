/* no3d.c - the 3D engine as a build without it sees it (docs/sis.md, "The attach"): GLOS's loadable sis module
 * (`make kmod-sis`), whose attach draws the desktop with the 2D engine alone. chip.c's mode code names two of tri.c's
 * (sis_set_mode keeps the Turbo Queue off with 3D on unless sis_3d_tq; sis_text_mode ends a 3D session): the attach
 * calls neither, and here no 3D session ever begins (sis.d3 stays 0). tri.c and tex.c (FPU code) stay out of the
 * kernel. DOS-GL's and Glide's builds link tri.c (libsis.a, Glide's HAL) and never this file. */
#include "sis/sis6326.h"

int sis_3d_tq;
void sis_3d_end(void) { sis.d3 = 0; }
