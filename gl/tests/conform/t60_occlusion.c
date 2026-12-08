/* t60: GL_ARB_occlusion_query (D9). A wall is drawn with depth; then three quads, each inside a query: one wholly
 * behind the wall (0 samples), one wholly in front (its area: 100 x 50 = 5,000), and two quads in one query (10,000:
 * one in front of the wall, one behind where the wall isn't). The counts are the test's own checks; the frame (t60_0) shows the scene. Then a query's result read
 * before and after asking whether it is available, and an empty query (0). Skipped without the extension. */
#define GL_GLEXT_PROTOTYPES 1
#include "ct.h"
#include <GL/glext.h>

static void rect(float x0, float y0, float x1, float y1, float z)
{
    glBegin(GL_QUADS);
    glVertex3f(x0, y0, z); glVertex3f(x1, y0, z); glVertex3f(x1, y1, z); glVertex3f(x0, y1, z);
    glEnd();
}

void ct_run(void)
{
    GLuint q[4], r[4], avail = 0;
    GLint bits = 0;
    int i;
    if (!ct_has("GL_ARB_occlusion_query")) {
        ct_log("CT-SKIP no GL_ARB_occlusion_query");
        return;
    }
    glClearColor(0.1f, 0.1f, 0.15f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glColor3f(0.5f, 0.5f, 0.6f);
    rect(100, 100, 400, 400, 0.0f);                     /* (the wall) */
    glGetQueryivARB(GL_SAMPLES_PASSED_ARB, GL_QUERY_COUNTER_BITS_ARB, &bits);
    ct_check("bits", bits >= 16, "the counter has %d bits", (int)bits);
    glGenQueriesARB(4, q);
    glColor3f(1, 0, 0);
    glBeginQueryARB(GL_SAMPLES_PASSED_ARB, q[0]);
    rect(150, 150, 250, 200, -0.5f);                    /* (behind the wall: glOrtho's -1..1 puts +z nearer) */
    glEndQueryARB(GL_SAMPLES_PASSED_ARB);
    glColor3f(0, 1, 0);
    glBeginQueryARB(GL_SAMPLES_PASSED_ARB, q[1]);
    rect(150, 250, 250, 300, 0.5f);                     /* (in front) */
    glEndQueryARB(GL_SAMPLES_PASSED_ARB);
    glColor3f(0, 0, 1);
    glBeginQueryARB(GL_SAMPLES_PASSED_ARB, q[2]);
    rect(350, 300, 450, 350, 0.5f);                     /* (in front: all of it, 5,000 too) */
    rect(500, 300, 600, 350, -0.5f);                    /* (behind, but no wall there: 5,000 more) */
    glEndQueryARB(GL_SAMPLES_PASSED_ARB);
    glBeginQueryARB(GL_SAMPLES_PASSED_ARB, q[3]);       /* (empty) */
    glEndQueryARB(GL_SAMPLES_PASSED_ARB);
    for (i = 0; i < 4; i++) {
        GLuint a = 0;
        glGetQueryObjectuivARB(q[i], GL_QUERY_RESULT_AVAILABLE_ARB, &a);
        glGetQueryObjectuivARB(q[i], GL_QUERY_RESULT_ARB, &r[i]);
        glGetQueryObjectuivARB(q[i], GL_QUERY_RESULT_AVAILABLE_ARB, &avail);
        ct_log("query %d: %u samples (available before %u, after %u)", i, (unsigned)r[i], (unsigned)a, (unsigned)avail);
    }
    ct_check("hidden", r[0] == 0, "%u samples behind the wall", (unsigned)r[0]);
    ct_check("visible", r[1] == 5000, "%u samples in front", (unsigned)r[1]);
    ct_check("two", r[2] == 10000, "%u samples for two quads", (unsigned)r[2]);
    ct_check("empty", r[3] == 0, "%u samples in an empty query", (unsigned)r[3]);
    ct_check("available", avail == 1, "the result available once read");
    ct_check("errors", glGetError() == GL_NO_ERROR, "no GL error");
    glDeleteQueriesARB(4, q);
    glDisable(GL_DEPTH_TEST);
    ct_frame("t60_0");
}
