/* envexact.c - GL_DGL_texture_env_exact (GL/dosgl.h; gl/docs/porting.md, "Is an environment drawn exactly?"): whether
 * the active unit's texture environment, as now set, is drawn exactly by this back end on this card.
 *
 * glGetTexEnviv and glGetTexEnvfv of GL_TEXTURE_ENV's GL_DGL_TEXTURE_ENV_EXACT reach dgl_env_exact_value (texture.c's
 * getters, for a name of none of theirs). The back end answers through its env_exact hook (backend.h): the decision
 * its combine builder makes when it draws (the Matrox's combine.c, dgl_stage_word; the Rage 128's, TNT2's, Savage4's
 * and the others' stage builders). A back end without the hook draws every environment GL defines exactly: the
 * software renderer, and the R300 and NV30 back ends, which generate a fragment program for each (gl/docs/dx9.md).
 *
 * Cold: nothing here runs unless a program asks. DGL_COLD and no constants (DJGPP's GCC puts a function's string and
 * floating-point constants in its object's .text, among the hot code's objects): its code goes after all other code,
 * and the extension's name with the cold data, so the drawing code keeps its places (gl/docs/backend-interface.md). */
#include "gl_tex.h"
#include "../backend/backend.h"
#include "mga/types.h"                  /* MGA_COLD_DATA */
#include <GL/glext.h>

/* GL_EXTENSIONS' entry (get.c; every card answers) */
const char dgl_env_exact_ext[] MGA_COLD_DATA = "GL_DGL_texture_env_exact ";

DGL_COLD int dgl_env_exact_value(GLenum pname, GLfloat *v)
{
    int exact;
    if (pname != GL_DGL_TEXTURE_ENV_EXACT)
        return 0;
    exact = !dgl_be->env_exact || dgl_be->env_exact(dgl_gl.active_unit);
    *v = (GLfloat)exact;                /* (converted: no constant) */
    return 1;
}
