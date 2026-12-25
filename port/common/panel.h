/* Live flight's counts on a second screen: the game's own HUD pieces, lettering and
 * menu sky. Drawn into a 256x192 picture of 8-bit dots any backend can show. */
#ifndef PORT_COMMON_PANEL_H
#define PORT_COMMON_PANEL_H

#include <stdint.h>

#include "panel_art.h"
#include "scores.h"

struct stage_play;

enum { PANEL_PARTS = 8 };

struct panel_rect { int16_t x, y, w, h; };

struct panel {
    uint8_t dots[PANEL_H][PANEL_W];
    uint8_t sky[PANEL_H][PANEL_W];           /* what is behind the parts */
    uint16_t colours[256];                   /* RGB555, red in the low bits */
    struct panel_rect changed[PANEL_PARTS];  /* what the last panel_draw redrew */
    unsigned n_changed;
    uint32_t shown[PANEL_PARTS];             /* the value each part shows */
    unsigned n_colours;                      /* how many are taken */
    struct panel_palette { uint32_t key; uint8_t dot[16]; } palettes[24];
    unsigned n_palettes;
    const struct panel_art *art;
};

/* The sky, the colours and every part, for the dream just loaded. Without a dream (NULL),
 * the sky alone. */
void panel_init(struct panel *p, const struct stage_play *sp, const struct panel_art *art);
/* Redraws the parts whose value has changed. */
void panel_draw(struct panel *p, const struct stage_play *sp);
/* The table of best scores in place of the parts: the pane, then a page on it, its columns closer
 * together than the game's. The colours may be new after each page. */
void panel_scores_init(struct panel *p, const struct panel_art *art);
void panel_scores(struct panel *p, const struct gmem *mem, const struct score_view *v, enum score_page page);
/* The stars' colours at a tick; writes PANEL_TWINKLES of them from PANEL_STAR on. */
enum { PANEL_STAR = 0, PANEL_TWINKLES = 4 };
void panel_twinkle(uint16_t colours[PANEL_TWINKLES], unsigned tick);

#endif
