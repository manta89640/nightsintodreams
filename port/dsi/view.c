#include <nds.h>

#include "sky.h"
#include "view.h"

void view_init(void)
{
    videoSetMode(MODE_5_3D);
    glInit();
    glEnable(GL_TEXTURE_2D);
    glClearColor(3, 3, 5, 31);
    glClearPolyID(63);
    glClearDepth(GL_MAX_DEPTH);
    glViewport(0, 0, 255, 191);
    sky_init();
}

/* One raw vertex unit per pixel, as libnds's gl2d does: scaled any coarser,
 * rounding in the transform shifts texels by a row. */
void view_screen_space(void)
{
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrthof32(0, SCREEN_WIDTH, SCREEN_HEIGHT, 0, -inttof32(1), inttof32(1));
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
}
