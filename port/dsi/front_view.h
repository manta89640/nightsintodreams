/* The main screen in the front end: a 16-bit picture in front of the 3D layer
 * and one of 256 colours behind it, in the banks the dreams' skies use. */
#ifndef PORT_DSI_FRONT_VIEW_H
#define PORT_DSI_FRONT_VIEW_H

#include <stdint.h>

void front_view_open(void);      /* both clear, the screen black */
void front_view_close(void);     /* leaves the screen black, for whatever comes next to show again */

uint16_t *front_view_picture(void);              /* 256 wide, 192 high; 0 where the 3D layer shows */
void front_view_behind(unsigned y, const uint8_t dots[256]);
void front_view_colour(uint8_t dot, uint16_t rgb555);

/* The game's colour offset, -256 (black) to 256 (white). Call it right after a vblank. */
void front_view_light(int offset);

#endif
