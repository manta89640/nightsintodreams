/* DSi live flight only. Keep the recorded demos on the Saturn's view. */
#ifndef PORT_DSI_FLIGHT_VIEW_H
#define PORT_DSI_FLIGHT_VIEW_H

#include "common/terrain.h"

struct stage_play;

enum {
    FLIGHT_FAR = 960,           /* with time to spare; under load as near as the Saturn's */
    FLIGHT_NEAR = 672,
    FLIGHT_FADE = 224,          /* the last units fade out */
    /* Four independent vertices per quad, plus room for screen clipping
     * in the 6144-vertex geometry RAM. */
    FLIGHT_QUADS = 1400,
};

void flight_view_init(struct stage_play *play, struct terrain_state *terrain);
void flight_view_step(struct stage_play *play);

/* How far the view reaches now, in units: a multiple of 8, a Z bucket. */
extern int flight_far;
/* After each picture: what its ticks and drawing took. Shortens the view
 * before pictures come late, lengthens it again when they are quick. */
void flight_view_load(struct stage_play *play, struct terrain_state *terrain, unsigned us);

/* The terrain list is farthest first. Keep all models, sprites and HUD,
 * then spend the remaining space on the nearest ground across both grids. */
static inline unsigned flight_terrain_start(const struct terrain_out *out, unsigned models)
{
    unsigned room = models < FLIGHT_QUADS ? FLIGHT_QUADS - models : 0;
    unsigned i = out->count > room ? out->count - room : 0;
    while (i < out->count && out->cmds[out->linked_order[i]].z_bucket >= flight_far / 8)
        ++i;
    return i;
}

#endif
