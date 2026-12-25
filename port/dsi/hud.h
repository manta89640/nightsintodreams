/* The lower screen in live flight: the counts, over a night sky (common/panel.c). */
#ifndef PORT_DSI_HUD_H
#define PORT_DSI_HUD_H

#include "common/scores.h"

struct stage_play;

void hud_open(const struct stage_play *sp);   /* for the dream just loaded, or NULL: no counts */
void hud_draw(const struct stage_play *sp);   /* sends on what has changed */
/* The table of best scores instead, until the next hud_open; mem: 0NIGHTS and PLTEX. */
void hud_scores(const struct gmem *mem, const struct score_view *v, enum score_page page);
void hud_capture(const char *label);          /* the screen as it is in VRAM, for tools/dsi_run.py */

#endif
