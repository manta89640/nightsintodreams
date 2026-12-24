/* The game outside its dreams, on the DSi: the title for now. */
#ifndef PORT_DSI_FRONT_H
#define PORT_DSI_FRONT_H

#include <stdbool.h>
#include <stdint.h>

enum front_next { FRONT_STAYS, FRONT_TO_SELECT, FRONT_TO_DEMO, FRONT_OFF };

bool front_title_open(void);
/* Runs the next picture, two ticks, and returns once it is due to be seen. */
enum front_next front_title_frame(void);
void front_title_close(void);            /* frees what the dreams need the memory for */

/* The dream (a landtex.h number) of the demo after the last one, as the title goes through
 * them: func_060458E0's list, without those whose dream isn't ported. */
unsigned front_next_demo(void);

/* The boot check: the title for some pictures, with two screenshots and the timings. */
bool front_check(void);

#endif
