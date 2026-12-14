/* unit.c - runs unit_run() and reports. */
#include "unit.h"

int unit_failures, unit_checks;

int main(void)
{
    unit_run();
    printf("%d checks, %d failures\n", unit_checks, unit_failures);
    return unit_failures != 0;
}

/* D8's unit helpers (ext.c) for the tests that link the front end without it: the fixed function's two units */
__attribute__((weak)) int dgl_ff_unit(void) { return 1; }
__attribute__((weak)) int dgl_coord_sets(void) { return 2; }
__attribute__((weak)) int dgl_active_units(void) { return 2; }
/* dgl/log.c's DGL-STUB note (fogcoord.c's glPushAttrib) for the tests that link the front end without it */
__attribute__((weak)) void dgl_stub_hit(const char *name, int *seen) { (void)name, (void)seen; }
/* dgl/log.c's lines (texq.c's DGL-WARN) for the same tests */
__attribute__((weak)) void dgl_logf(const char *fmt, ...) { (void)fmt; }
