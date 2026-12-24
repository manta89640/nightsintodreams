/* DSi live flight only. Keep the recorded demos on the Saturn's view. */
#ifndef PORT_DSI_FLIGHT_VIEW_H
#define PORT_DSI_FLIGHT_VIEW_H

#include "common/stage.h"

enum {
    FLIGHT_FAR = 960,
    FLIGHT_FADE = 736,
    /* Four independent vertices per quad, plus room for screen clipping
     * in the 6144-vertex geometry RAM. */
    FLIGHT_QUADS = 1400,
};

static inline void flight_view_init(struct stage_play *play, struct terrain_state *terrain)
{
    play->far_clip = FLIGHT_FAR << 16;
    /* At the back of a 352-wide view with a 256-unit focal length. */
    terrain->view_half_width = FLIGHT_FAR * 176 * 256;
    terrain->vdp1_left1 = TERRAIN_MAX_QUADS + 1;
}

/* The terrain list is farthest first. Keep all models, sprites and HUD,
 * then spend the remaining space on the nearest ground across both grids. */
static inline unsigned flight_terrain_start(const struct terrain_out *out, unsigned models)
{
    unsigned room = models < FLIGHT_QUADS ? FLIGHT_QUADS - models : 0;
    unsigned i = out->count > room ? out->count - room : 0;
    while (i < out->count && out->cmds[out->linked_order[i]].z_bucket >= FLIGHT_FAR / 8)
        ++i;
    return i;
}

#endif
