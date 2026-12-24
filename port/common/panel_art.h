/* What the second screen (panel.c) is drawn with, from the game's own menus: the sky
 * behind the dream select, the dreams' names as shown before their films, and the
 * lettering. All of it is read from the disc's files. */
#ifndef PORT_COMMON_PANEL_ART_H
#define PORT_COMMON_PANEL_ART_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    PANEL_W = 256, PANEL_H = 192,
    PANEL_DREAMS = 6,
    PANEL_NAME_W = 192, PANEL_NAME_H = 40,      /* the most a name takes */
    PANEL_LINE_W = 136, PANEL_LINE_H = 8,       /* and the line under it */
    PANEL_LETTERS = 52, PANEL_LETTER_W = 8, PANEL_LETTER_H = 16,
};

/* A picture of 4-bit dots, the left one first, and its colours (RGB555); dot 0 is clear. */
struct panel_name {
    uint8_t dots[PANEL_NAME_W * PANEL_NAME_H / 2];
    uint16_t colours[16];
    uint8_t w, h;
};
struct panel_line {
    uint8_t dots[PANEL_LINE_W * PANEL_LINE_H / 2];
    uint16_t colours[16];
    uint8_t w, h;
};

struct panel_art {
    uint8_t cloud[PANEL_H][PANEL_W];            /* how light the clouds are, 0 where there are none */
    struct panel_name name[PANEL_DREAMS];
    struct panel_line line[PANEL_DREAMS];       /* "~the IDEAL~" */
    uint8_t letters[PANEL_LETTERS][PANEL_LETTER_W * PANEL_LETTER_H / 2];
    uint16_t letter_colours[16];
};

struct panel_file { const uint8_t *p; size_t size; };

/* The files, unpacked. */
struct panel_files {
    struct panel_file nights;                   /* 0NIGHTS */
    struct panel_file pltex;                    /* PLTEX: the lettering */
    struct panel_file selecth;                  /* SELECTH: the names */
    struct panel_file select, select_s;         /* the sky's map and colours, and its cells */
};

/* False if something is missing or not as expected. */
bool panel_art_read(struct panel_art *art, const struct panel_files *files);

/* A letter's place in letters; the first, a blank, for what there is none of. Capitals only. */
unsigned panel_letter(char c);

#endif
