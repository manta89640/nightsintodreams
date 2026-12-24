/* Fits rectangles of many sizes into a few pages, tightly: a dream's textures take over
 * 95% of the room the DS has for them. */
#ifndef PORT_COMMON_PACK_H
#define PORT_COMMON_PACK_H

#include <stdint.h>

struct pack_page { uint16_t w, h; };

struct pack_rect {
    uint16_t w, h;
    uint16_t id;             /* the caller's */
    int16_t page;            /* where it went, or -1 */
    uint16_t x, y;
};

/* Sorts the rectangles and places them; returns how many didn't fit. */
unsigned pack_rects(struct pack_rect *rects, unsigned n, const struct pack_page *pages, unsigned n_pages);

#endif
