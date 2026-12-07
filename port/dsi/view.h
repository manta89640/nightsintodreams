/* The DSi viewers: development tools until the game loop is ported. */
#ifndef PORT_DSI_VIEW_H
#define PORT_DSI_VIEW_H

#include <stdint.h>

void view_init(void);           /* 3D engine on the main screen */
void view_screen_space(void);   /* projection with one vertex unit per pixel */

void tileview_enter(void);
void tileview_frame(uint32_t pad_pressed);

struct landview_stats {
    unsigned commands;          /* VDP1 commands the terrain renderer emitted and we drew */
    unsigned missing;           /* of those, drawn untextured: texture not uploaded */
    unsigned ds_polygons;       /* what the DS 3D engine stored after clipping */
    unsigned ds_vertices;
    unsigned render_us;         /* terrain_render */
    unsigned draw_us;           /* translating and submitting the list */
};

void landview_enter(void);      /* the stage's demo, from its start */
void landview_advance(unsigned ticks);  /* runs the demo on without drawing */
void landview_music(void);      /* starts the stage's music; it changes with the stage */
void landview_frame(uint32_t pad_held, uint32_t pad_pressed, struct landview_stats *stats);

#endif
