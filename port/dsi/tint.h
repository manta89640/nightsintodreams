/* The game's fades and flashes (port/common/fade.h) on the main screen. The
 * Saturn adds a colour to every layer; the DS can only bring a screen nearer to
 * white or black by sixteenths (the master brightness), which goes for what the
 * three colours have in common, and add a layer of one colour, the sprites', for
 * a flash's yellow. */
#ifndef PORT_DSI_TINT_H
#define PORT_DSI_TINT_H

#include "common/fade.h"

void tint_init(void);
/* With the picture it goes with, as sky_draw. */
void tint_set(const struct colour_offsets *c);
/* In the blanking, from the backgrounds' thread. */
void tint_vblank(void);
/* The same done to a capture, which the hardware's comes after. */
void tint_capture(uint16_t *pixels);

#endif
