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

/* The last frame's drawing, each step re-run alone and timed (the boot
 * check): cycles of the 33.5 MHz bus clock, the mean of a few runs. */
struct landview_profile {
    unsigned quads, model_cmds;
    unsigned terrain_render, terrain_convert, model_convert;
    unsigned verts, cand_quads, patches;   /* projected; in patches with any; patches projected */
    unsigned phase[7];   /* terrain_render's: setup, scan, hooks, patch cull, project, quads, sort */
};
void landview_profile(struct landview_profile *p);

void landview_enter(void);      /* the stage's demo, from its start */
void landview_advance(unsigned ticks);  /* runs the demo on without drawing */
void landview_music(void);      /* starts the stage's music; it changes with the stage */
/* With stats, one tick a call (the boot check); without, as many ticks as
 * real time asks for, in draw pairs. */
void landview_frame(uint32_t pad_held, uint32_t pad_pressed, struct landview_stats *stats);
void landview_pace_reset(void);  /* start real-time pacing from now */
void landview_pace_stats(unsigned *ticks, unsigned *frames);  /* since the reset */
void landview_pace_times(unsigned *ticks_ms, unsigned *terrain_ms, unsigned *draw_ms,
                         unsigned *sky_ms);

#endif
