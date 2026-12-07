/* The stage's VDP2 background layers behind the 3D layer: the sky (NBG0),
 * and over it Alps' mountains (RBG0) or Forest's canopy (NBG1); in Magnet
 * the storm (NBG0) over the clouds (RBG0). */
#ifndef PORT_DSI_SKY_H
#define PORT_DSI_SKY_H

#include <stdbool.h>

#include "common/sky_scroll.h"

void sky_init(void);
bool sky_load(unsigned vdp2_stage);   /* false if the stage has no back layer or no snapshot */
void sky_show(bool on);
/* Shows each layer's 352x224 Saturn window at its scroll, scaled to 256x192. */
void sky_draw(const struct sky_scroll *s);

/* The vblank thread's time updating the layers (us, since boot) and its whole redraws. */
void sky_stats(unsigned *us, unsigned *fills);

#endif
