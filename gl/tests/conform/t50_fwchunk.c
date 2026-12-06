/* t50: one chunk of Fifth Wheel's world as the game draws it (fw_chunk.h: the town crossing of its mission, 412
 * triangles at the MEDIUM detail, 801 vertices of GL_SHORT positions and unsigned-byte colours, the game's own
 * modelview and projection), by one glDrawElements: the transform engines' bring-up case (gl/docs/dx7.md X3's for the
 * Radeon 7500; the R200 T&L plan's RT2 for the RV280), drawn by the CPU's path on cards without one. Depth test and
 * back-face culling on; no lighting, fog or texture. Frame t50_0. */
#include "ct.h"
#include "fw_chunk.h"

void ct_run(void)
{
    glViewport(0, 0, CT_W, CT_H);
    glClearColor(0xCF / 255.0f, 0xE6 / 255.0f, 0xF5 / 255.0f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glShadeModel(GL_SMOOTH);
    glMatrixMode(GL_PROJECTION);
    glLoadMatrixf(fw_projection);
    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixf(fw_modelview);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(3, GL_SHORT, 8, fw_pos);
    glColorPointer(4, GL_UNSIGNED_BYTE, 0, fw_rgba);
    glDrawElements(GL_TRIANGLES, FW_DRAW_TRIS * 3, GL_UNSIGNED_SHORT, &fw_idx[FW_DRAW_FIRST][0]);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
    ct_frame("t50_0");
}
