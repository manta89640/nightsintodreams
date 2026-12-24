/* The lower screen in live flight: the counts, over a night sky (common/panel.c). */
#ifndef PORT_DSI_HUD_H
#define PORT_DSI_HUD_H

struct stage_play;

void hud_open(const struct stage_play *sp);   /* for the dream just loaded; the log leaves the screen */
void hud_draw(const struct stage_play *sp);   /* sends on what has changed */
void hud_capture(const char *label);          /* the screen as it is in VRAM, for tools/dsi_run.py */

#endif
