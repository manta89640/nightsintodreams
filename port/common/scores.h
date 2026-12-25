/* The five best scores of each dream, and the table that shows them after a dream
 * (asm/game/060464CC.s): the totals, then on a press the points of each mare. */
#ifndef PORT_COMMON_SCORES_H
#define PORT_COMMON_SCORES_H

#include <stdbool.h>
#include <stdint.h>

#include "gmem.h"

enum { SCORE_DREAMS = 8, SCORE_PLACES = 5, SCORE_MARES = 4, SCORE_NAME = 8, SCORE_SLOTS = 5 };

struct score_entry {
    uint8_t who;                         /* a save slot, or from SCORE_SLOTS on one of the game's own names */
    int8_t boss;                         /* the Nightmaren fought, -1 for none */
    uint8_t times;                       /* what it multiplied the score by, in tenths; below 10: nothing */
    uint8_t link;                        /* the longest */
    uint32_t total, mare[SCORE_MARES];
};

struct score_table {
    struct score_entry best[SCORE_DREAMS][SCORE_PLACES];   /* by stage number / 2 */
};

/* As in a new save. mem holds 0NIGHTS, here and below. */
bool scores_reset(struct score_table *t, const struct gmem *mem);
/* Returns the place it takes, or -1. */
int scores_add(struct score_table *t, unsigned dream, const struct score_entry *e);

/* func_0601D1C0: 0 is A. Column: a mare, or SCORE_MARES for the total. */
enum { SCORE_GRADES = 6 };
unsigned score_grade(const struct gmem *mem, unsigned dream, unsigned column, uint32_t points);

/* A page as pattern names, SCORE_COLUMNS of which the screen shows; 0 is clear. */
enum { SCORE_ROWS = 28, SCORE_COLUMNS = 44, SCORE_MAP_W = 64 };
enum score_page { SCORE_TOTALS, SCORE_BY_MARE, SCORE_HIDDEN };
typedef uint16_t score_map[SCORE_ROWS][SCORE_MAP_W];
struct score_view {
    const struct score_table *table;
    const struct score_entry *own;       /* the dream just played */
    unsigned dream;
    int place;                           /* its, or -1: then it has a row of its own below */
    const char (*names)[SCORE_NAME];     /* of the save slots */
};
void scores_write(score_map map, const struct gmem *mem, const struct score_view *v, enum score_page page);

/* A cell's 32 bytes of 4-bit dots, the left one first, from PLTEX at 0x00280000; and its 16
 * colours, RGB555, from 0NIGHTS. NULL for none. */
const uint8_t *score_cell(const struct gmem *mem, uint16_t name);
const uint8_t *score_colours(const struct gmem *mem, uint16_t name);

#endif
