/* A 352x224 or 704x224 picture made 256x192, each new dot the mean of what it
 * covers, so that thin letters stay whole. */
#ifndef PORT_COMMON_FRONT_SHRINK_H
#define PORT_COMMON_FRONT_SHRINK_H

#include <stdint.h>

enum { SHRINK_W = 256, SHRINK_H = 192, SHRINK_LINES = 224 };

/* Gives line y of the picture, from dot x on: RGB555 with bit 15 set, or 0 where it is clear. */
typedef void (*shrink_line_fn)(const void *picture, unsigned x, unsigned y, unsigned n, uint16_t *line);

/* The new dots of rows y0 to y1 and columns x0 to x1 (not the last ones), into to[y * SHRINK_W + x].
 * width: 352 or 704. A dot that is less than half covered is clear (0). */
void front_shrink(shrink_line_fn line, const void *picture, unsigned width,
                  unsigned x0, unsigned y0, unsigned x1, unsigned y1, uint16_t *to);

/* The new columns and rows that show some of the picture's. */
struct shrink_rect { unsigned x0, y0, x1, y1; };
struct shrink_rect front_shrink_rect(unsigned width, unsigned x, unsigned y, unsigned w, unsigned h);

#endif
