/* The game outside its dreams, on the DSi: the title and the dream select. */
#ifndef PORT_DSI_FRONT_H
#define PORT_DSI_FRONT_H

#include <stdbool.h>
#include <stdint.h>

enum front_next { FRONT_STAYS, FRONT_TO_SELECT, FRONT_TO_DEMO, FRONT_OFF };

bool front_title_open(void);
/* Runs the next picture, two ticks, and returns once it is due to be seen. */
enum front_next front_title_frame(void);
void front_title_close(void);            /* frees what the dreams need the memory for */

/* The same for the dream select: to the title, or to the dream it says (a landtex.h number). */
enum select_next { SELECT_STAYS, SELECT_TO_THE_TITLE, SELECT_TO_DREAM, SELECT_OFF };
bool front_select_open(void);
enum select_next front_select_frame(unsigned *land);
void front_select_close(void);

/* The dream (a landtex.h number) of the demo after the last one, as the title goes through
 * them: func_060458E0's list, without those whose dream isn't ported. */
unsigned front_next_demo(void);

/* The boot check: the title and the select for some pictures, with screenshots and the timings. */
bool front_check(void);

#endif
