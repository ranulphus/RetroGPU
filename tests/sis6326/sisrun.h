/* sisrun.h - what the SiS 6326 probes share (docs/sis6326.md, SI1): the log file, each step named before it runs
 * (so a hang names its step), the card opened with its state as found logged, and closed with the layer's restore
 * checked. */
#ifndef SISRUN_H
#define SISRUN_H
#include "sis6326/sis6326.h"

/* HX_LOGFILE = <HX_OUT or C:\OUT>\<file> unless the caller set one; then hx_init (the probe's own arguments only) */
void sisrun_init(char **argv, const char *prog, const char *file);
/* "<PROG>-STEP n <what>", on COM1 and in the file (flushed) before the step runs */
void sisrun_step(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* find and map, the found registers logged; test "map". 0, or -1 (hx_done already called) */
int  sisrun_open(void);
/* a mode of w x h at bpp found and set; test "mode-<bpp>" */
int  sisrun_mode(int w, int h, int bpp, sis_mode *m);
/* the engine's state (test "engine": never stuck), the layer's close (test "restore"), then hx_done */
void sisrun_close(void);
extern const char *sisrun_prog;

#endif
