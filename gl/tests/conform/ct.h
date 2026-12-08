/* ct.h - conformance test harness (PRD §11.5, D16).
 *
 * Each tests/conform/tNN_*.c is plain OpenGL 1.1 and defines ct_run(). It
 * is built twice: for DOS against DOS-GL (ct_dos.c) and for the Linux host
 * against Mesa's OSMesa (ct_host.c), whose frames are the references. Both
 * render 640x480 and save frames with ct_frame(). */
#ifndef CT_HARNESS_H
#define CT_HARNESS_H
#include <GL/gl.h>
#include <stddef.h>

#define CT_W 640
#define CT_H 480
/* Stencil bits a test asks for: the Makefile sets CT_STENCIL for those that
   use it (t33); 0 for the rest, whose contexts stay as they were. */
#ifndef CT_STENCIL
#define CT_STENCIL 0
#endif

#ifndef CT_DEPTH
#define CT_DEPTH 16                             /* (a test's depth bits: gl/Makefile's ct_flags) */
#endif
#ifndef CT_SAMPLES
#define CT_SAMPLES 0                            /* (samples a pixel a test asks for, D3: t47, t48; DOS only) */
#endif

void ct_run(void);                      /* the test */
void ct_frame(const char *name);        /* read back the frame being drawn and save <name>.ppm */
void ct_log(const char *fmt, ...);      /* free-form result line */
void ct_check(const char *name, int ok, const char *fmt, ...);   /* a check of the test's own (HX-TEST; the
                                           reference's build prints it, nothing judges it there) */
void *ct_proc(const char *name);        /* an extension's entry point, as programs get one (OSMesa exports only some
                                           as symbols; DOS-GL: dglGetProcAddress) */

/* Whether the renderer advertises an extension. A test of a feature not everywhere skips itself without it:
 * ct_log("CT-SKIP ...") and no frames (tools/conform/run.py then reports SKIPPED). */
static __attribute__((unused)) int ct_has(const char *ext)
{
    const char *all = (const char *)glGetString(GL_EXTENSIONS), *p;
    size_t n = 0;
    while (ext[n])
        n++;
    for (p = all; p && *p; ) {
        const char *e = p;
        size_t k = 0;
        while (e[k] && e[k] != ' ')
            k++;
        if (k == n) {
            size_t i = 0;
            while (i < n && e[i] == ext[i])
                i++;
            if (i == n)
                return 1;
        }
        p = e + k;
        while (*p == ' ')
            p++;
    }
    return 0;
}

#endif
