/* The game outside its dreams, on the DSi: the title, the dream select and the lost night. */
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

/* A lost night's screen, a picture each vblank. False once it is over. */
bool front_over_open(void);
bool front_over_frame(void);
void front_over_close(void);

/* Enters a dream that was done in the records, and says what the table of scores shows for it. */
struct dream_result;
struct score_view;
void front_add_result(const struct dream_result *r, struct score_view *v);
/* Writes the records and the last dream chosen to the card, if there is one and they have changed. */
void front_save(void);

/* The dream (a landtex.h number) of the demo after the last one, as the title goes through
 * them: func_060458E0's list, without those whose dream isn't ported. */
unsigned front_next_demo(void);

/* The boot check: the title and the select for some pictures, with screenshots and the timings. */
bool front_check(void);

#endif
