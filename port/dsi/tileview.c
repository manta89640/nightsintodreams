/*
 * Landscape tile viewer: the current stage's GTX tiles drawn by the DS 3D
 * engine with the stage's own CLUTs, one 24x24 quad per tile-table entry.
 */
#include <nds.h>
#include <stdio.h>

#include "landtex.h"
#include "platform/platform.h"
#include "sky.h"
#include "vdp1_gx.h"
#include "view.h"

#define COLS     10
#define ROWS     8
#define PER_PAGE (COLS * ROWS)

static unsigned page, fog;

static unsigned pages(void)
{
    return (landtex_land()->n_entries + PER_PAGE - 1) / PER_PAGE;
}

static void show_status(void)
{
    const struct land *l = landtex_land();
    consoleClear();
    printf("Landscape tiles: %s\n", landtex_name(landtex_stage()));
    printf("%u tiles, %u table entries\n\n", l->n_tiles, l->n_entries);
    printf("Page %u/%u   fog level %u/%u\n\n", page + 1, pages(), fog, LAND_FOG_LEVELS - 1);
    printf("Left/Right  page\nUp/Down     fog level\nSelect      next stage\n"
           "Start       landscape view\n");
}

void tileview_enter(void)
{
    page = fog = 0;
    glDisable(GL_FOG);
    landtex_upload();          /* the landscape view reuses the same VRAM */
    sky_show(false);
    glClearColor(3, 3, 5, 31);
    view_screen_space();
    show_status();
}

static void quad(int x, int y, unsigned entry)
{
    const int s = LAND_TILE_SIZE;
    if (!landtex_bind(entry, fog))
        return;
    vdp1_gx_wait();                  /* the landscape viewer's last list */
    glBegin(GL_QUADS);
    glColor3b(255, 255, 255);
    glTexCoord2t16(0, 0);
    glVertex3v16(x, y, 0);
    glTexCoord2t16(0, s << 4);
    glVertex3v16(x, y + s, 0);
    glTexCoord2t16(s << 4, s << 4);
    glVertex3v16(x + s, y + s, 0);
    glTexCoord2t16(s << 4, 0);
    glVertex3v16(x + s, y, 0);
    glEnd();
}

void tileview_frame(uint32_t pad)
{
    if (pad & PAD_Z) {
        landtex_load(landtex_stage() + 1);
        tileview_enter();
    }
    if (pages() && (pad & (PAD_LEFT | PAD_RIGHT))) {
        page = (page + (pad & PAD_RIGHT ? 1 : pages() - 1)) % pages();
        show_status();
    }
    if (pad & (PAD_UP | PAD_DOWN)) {
        fog = (fog + (pad & PAD_DOWN ? 1 : LAND_FOG_LEVELS - 1)) % LAND_FOG_LEVELS;
        show_status();
    }

    glPolyFmt(POLY_ALPHA(31) | POLY_CULL_NONE);
    for (unsigned k = 0; k < PER_PAGE; k++)
        quad(8 + (int)(k % COLS) * LAND_TILE_SIZE, (int)(k / COLS) * LAND_TILE_SIZE, page * PER_PAGE + k);
    glFlush(0);
}
