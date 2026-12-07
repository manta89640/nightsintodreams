/* The stage's VDP2 sky layer (NBG0) behind the 3D layer. */
#ifndef PORT_DSI_SKY_H
#define PORT_DSI_SKY_H

#include <stdbool.h>

void sky_init(void);
bool sky_load(unsigned vdp2_stage);   /* false if the stage has no NBG0 or no snapshot */
void sky_show(bool on);
/* Shows the Saturn's 352x224 window at (x, y) of the layer, scaled to 256x192. */
void sky_draw(int x, int y);

#endif
