/* The DSi viewers: development tools until the game loop is ported. */
#ifndef PORT_DSI_VIEW_H
#define PORT_DSI_VIEW_H

#include <stdint.h>

void view_init(void);           /* 3D engine on the main screen */
void view_screen_space(void);   /* projection with one vertex unit per pixel */

void tileview_enter(void);
void tileview_frame(uint32_t pad_pressed);

struct landview_stats {
    unsigned patches;           /* patches in view after culling */
    unsigned quads_wanted;      /* quads in those patches that pass the game's per-quad test */
    unsigned quads_drawn;       /* after the game's per-frame cap */
    unsigned ds_polygons;       /* what the DS 3D engine stored after clipping */
    unsigned ds_vertices;
};

void landview_enter(void);      /* camera placed over the middle of the stage */
void landview_frame(uint32_t pad_held, uint32_t pad_pressed, struct landview_stats *stats);

#endif
