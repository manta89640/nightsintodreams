/* DSi stage renderer and diagnostic views. */
#ifndef PORT_DSI_VIEW_H
#define PORT_DSI_VIEW_H

#include <stdbool.h>
#include <stdint.h>

void view_init(void);           /* 3D engine on the main screen */
void view_screen_space(void);   /* projection with one vertex unit per pixel */

void tileview_enter(void);
void tileview_frame(uint32_t pad_pressed);

struct landview_stats {
    unsigned commands;          /* VDP1 commands the terrain renderer emitted and we drew */
    unsigned terrain_quads;     /* of those, the terrain's */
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

/* A demo's recorded input, or a dream to play: from its beginning, or for the checks from
 * where NiGHTS takes off. */
enum dream_from { DREAM_DEMO, DREAM_FROM_START, DREAM_IN_FLIGHT };
bool landview_enter(enum dream_from from);
void landview_advance(unsigned ticks);  /* runs the demo on without drawing */
bool landview_demo_over(void);  /* the recording has played to its end */
/* How the dream being played stands: once it has ended nothing moves on. */
struct dream_result;
void landview_result(struct dream_result *out);
/* The table of best scores on the lower screen. */
struct score_view;
void landview_scores(const struct score_view *v, bool by_mare);
void landview_music(void);      /* starts the stage's music; it changes with the stage */
/* With stats, one tick a call (the boot check); without, as many ticks as
 * real time asks for, in draw pairs. */
void landview_frame(uint32_t pad_held, uint32_t pad_pressed, struct landview_stats *stats);
/* The pictures since the pacing reset (the first LANDVIEW_FRAME_LOG): times in us. */
#define LANDVIEW_FRAME_LOG 128
struct landview_frame_rec {
    unsigned tick;           /* the demo tick after it */
    unsigned interval_us;    /* since the picture before */
    unsigned vblanks;        /* from its frame's start to its list being ready: 2 or more is late */
    unsigned pairs;          /* pairs of ticks run for it */
    unsigned ticks_us, terrain_us, draw_us;   /* wall time, the music thread's included */
    unsigned music_us;       /* the music thread's rendering meanwhile */
    unsigned sky_us, sky_fills;   /* the layers' vblank thread meanwhile; its whole redraws */
    unsigned skips;          /* the music's skips meanwhile */
};
unsigned landview_frame_log(const struct landview_frame_rec **log);
/* Since the pacing reset, past the first 8: pictures, late ones, vblanks they lost. */
void landview_late(unsigned *pictures, unsigned *late, unsigned *late_vblanks);
#define LANDVIEW_WORST 5
const struct landview_frame_rec *landview_worst(void);   /* the worst pictures, by vblanks; skips first */
void landview_pace_reset(void);  /* start real-time pacing from now */
void landview_pace_stats(unsigned *ticks, unsigned *frames);  /* since the reset */
void landview_pace_times(unsigned *ticks_ms, unsigned *terrain_ms, unsigned *draw_ms,
                         unsigned *sky_ms);

#endif
