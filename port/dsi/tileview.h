#ifndef PORT_DSI_TILEVIEW_H
#define PORT_DSI_TILEVIEW_H

#include <stdbool.h>

void tileview_init(void);
bool tileview_open(unsigned stage);  /* index into the viewer's stage list */
void tileview_frame(void);           /* handles input and draws; call once per frame */

#endif
