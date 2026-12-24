/* Live flight's counts on a second screen: the game's own HUD pieces over a
 * night sky. Drawn into a 256x192 picture of 8-bit dots any backend can show. */
#ifndef PORT_COMMON_PANEL_H
#define PORT_COMMON_PANEL_H

#include <stdint.h>

struct stage_play;

enum { PANEL_W = 256, PANEL_H = 192, PANEL_PARTS = 8 };

struct panel_font {
    const uint8_t *dots;     /* 8x8 cells from first on, a byte a row, the left dot in bit 0 */
    unsigned first, count;
};

struct panel_rect { int16_t x, y, w, h; };

struct panel {
    uint8_t dots[PANEL_H][PANEL_W];
    uint8_t sky[PANEL_H][PANEL_W];           /* what is behind the parts */
    uint16_t colours[256];                   /* RGB555, red in the low bits */
    struct panel_rect changed[PANEL_PARTS];  /* what the last panel_draw redrew */
    unsigned n_changed;
    uint32_t shown[PANEL_PARTS];             /* the value each part shows */
    uint16_t bank_colr[16];
    unsigned n_banks;
    struct panel_font font;
};

/* The sky and the colours, for the dream just loaded; the next panel_draw draws every part.
 * Without a dream (NULL), the sky alone. */
void panel_init(struct panel *p, const struct stage_play *sp, const struct panel_font *font);
/* Redraws the parts whose value has changed. */
void panel_draw(struct panel *p, const struct stage_play *sp);
/* The stars' colours at a tick; writes PANEL_TWINKLES of them from PANEL_STAR on. */
enum { PANEL_STAR = 50, PANEL_TWINKLES = 4 };
void panel_twinkle(uint16_t colours[PANEL_TWINKLES], unsigned tick);

#endif
